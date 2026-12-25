// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The arithmetic of the tracer's histories: the unified denoiser's perceptual colour, its two averages over time and what its
// taps may weigh (rt_denoise_*.hlsl), the sun's shadow's coin tosses (rt_sun_time.hlsl), and a mirror image's place.
// Every length here is a count of frames at 60 pictures a second, times `rate`, the pictures a second over 60 (rt_history_scale): the same seconds
// at any rate. As fixed counts a memory lasted a second at 30 pictures and trailed, and an eighth of one at 240 and smoothed half as much. What counts
// rays and not time (kRtFreshFrames, kRtToldFrames, kRtDarkRays) is the same count at any rate.
// C++ compiles this file too (rt_reuse_tests.cpp): what a still light keeps, and how soon a changed one is followed.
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
float3 rt_unperceive(float3 v) {
    const float luma = exp2(max(v.x, 0.0f)) - 1.0f;
    const float share = v.x > 1e-7f ? luma / v.x : 0.0f;
    const float co = clamp(v.y, -2.0f * max(v.x, 0.0f), 2.0f * max(v.x, 0.0f)) * share, cg = clamp(v.z, -v.x, max(v.x, 0.0f)) * share;
    return float3(max(luma + co - cg, 0.0f), max(luma + cg, 0.0f), max(luma - co - cg, 0.0f));
}
// How far two perceived colours stand apart, by their luma or either chroma, the largest. (A chroma's range is twice the luma's.)
float rt_apart(float3 a, float3 b) {
    return max(abs(a.x - b.x), 0.5f * max(abs(a.y - b.y), abs(a.z - b.z)));
}

// ---- Two averages over time of one light. The slow one is what is shown; the fast one says where the light has gone, by the mean of the 3 x 3
// about the pixel. Each pixel keeps its own (rt_denoise_temporal.hlsl): with that mean in the memory itself every frame of a moving picture spread it again.
// What of the slow one lies past the fast one's own noise is dropped, the rest of its age with it; a jump the pixels about it are sure of starts both again.
// A light one ray in ten finds keeps all of itself, a lamp put out is gone within two frames.
static const float kRtFastFrames = 5.0f, kRtSlowFrames = 30.0f;
static const float kRtFreshFrames = 3.0f;  // what is left of an age where the light has changed
static const float kRtSpreadFrames = 16.0f;
static const float kRtBoxSpreads = 2.5f, kRtBoxSoft = 0.1f;

// How surely one of a pixel's nine is a lone bright ray: `top` the brightest's perceived luma, `first` and `square` the sums of all their lumas and of
// those squared. Measured against the others alone: with the ray in its own mean and spread nothing was ever past them. All nine then show their
// mean, so the ray's light is spread and none of it lost: the same test holds about each of the nine.
float rt_lone_room(float mean, float strays) {  // how far over the others' mean a ray is still one of them
    return 3.0f * strays + 0.1f * mean + 0.01f;
}
float rt_lone(float top, float first, float square, float count) {
    const float n = max(count - 1.0f, 1.0f), mean = (first - top) / n, strays = sqrt(max((square - top * top) / n - mean * mean, 0.0f));
    const float room = rt_lone_room(mean, strays);
    return count > 2.5f ? saturate((top - mean - room) / room) : 0.0f;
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

struct RtMemory {
    float3 slow, fast;
    float frames;  // behind the slow one; 0: nothing is remembered
    float spread;  // how far the light about the pixel strays from its fast average from frame to frame, perceived
    float stands;  // for how many frames at least the slow one stands this time (rt_shown_for); 0: for its own
    float taken;   // how much of this frame its fast average took (rt_remember's to say)
};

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

// How much of a young average (`frames` behind it) is what the picture showed there and not its own few rays' mean: all of it up to kRtYoungFrames,
// while the picture shows the older averages about it (rt_denoise_blur.hlsl), none from kRtShownFrames on. Kept beside the memory and never in it,
// the smooth patch gave way to four rays' grain on its fifth frame. What was shown stands for kRtShownFrames of them (RtMemory's `stands`).
static const float kRtYoungFrames = 4.0f, kRtShownFrames = 8.0f;
// Only as far as it agrees with the fast average: a light that has just changed is young too, and what was shown still holds the old one.
float rt_shown_for(RtMemory was, float3 shown) {
    const float3 fast = rt_perceive(was.fast);
    const float room = 3.0f * was.spread + 0.05f * fast.x + 5e-4f;
    return saturate((kRtShownFrames - was.frames) / (kRtShownFrames - kRtYoungFrames)) * saturate(2.0f - rt_apart(rt_perceive(shown), fast) / room);
}

float rt_box(float v, float mean, float fast, float room) {
    return clamp(v, min(mean, fast) - room, max(mean, fast) + room);
}

// How far a light strays, by its spread about the pixel (luma and both chromas) and its luma's from frame to frame, both together. The chromas
// count: a reservoir picks by the luma, so its light may stand still in that and be another sample's colour in each pixel.
float rt_stray(float3 room, float spread) {
    return sqrt(room.x * room.x + 0.25f * (room.y * room.y + room.z * room.z) + spread * spread);  // as rt_apart weighs them
}
// The most of a change from frame to frame that may count as noise: kRtGrainStrays times the pixels' own grain, and a little of the light (perceived).
// A light that changes where no pixel differs from its neighbours has changed: a flame's, a lamp's going by. Taken for noise it made its own room,
// and the averages went on showing the light of ten frames before.
static const float kRtGrainStrays = 2.0f, kRtGrainLight = 0.004f, kRtGrainDark = 2e-4f;
float rt_noise_most(float3 grain, float light) {
    return kRtGrainStrays * rt_stray(grain, 0.0f) + kRtGrainLight * light + kRtGrainDark;
}
// The grain where hardly a neighbour is the pixel's own surface (`count` of the nine, itself among them): a finger, a strap, a leaf a pixel wide.
// One pixel has no spread, so its rays' noise was taken for a light that changes: four frames held, no blur, and single dark pixels stood on
// Mario's gloves. What it strays by from its own memory (`strayed`, perceived) says it instead.
float3 rt_grain_alone(float3 grain, float3 strayed, float count) {
    return max(grain, max(strayed, strayed * -1.0f) * saturate((4.0f - count) / 3.0f));
}
// How many frames the noise asks for: so many that what is left of it is kRtGrainLight of the light, for noise falls as their root. A light without
// any is shown as it comes: thirty frames of it are no smoother, only later.
static const float kRtAskedLeast = 1.5f, kRtAskedDark = 3e-4f;
float rt_frames_asked(float3 grain, float spread, float light, float rate) {
    const float strays = rt_stray(grain, spread) / (kRtGrainLight * light + kRtAskedDark);
    return max(strays * strays, kRtAskedLeast) * rate;
}

// `now` the pixel's light this frame; `about` the mean light of the 3 x 3 of its surface; `mean` theirs, perceived, and `spread` their grain, the slope
// through them taken out (rt_grain); `most` the frames the slow average may hold here, at this `rate`. `changed`: how sure the light is another, 0 to 1.
RtMemory rt_followed(RtMemory was, float3 now, float3 about, float3 mean, float3 spread, float most, float rate, RT_OUT(float) changed) {
    RtMemory m = was;
    const float3 there = rt_perceive(about), before = rt_perceive(was.fast);
    const float error = max(was.spread, spread.x / 3.0f);
    const float step_ = rt_apart(there, before);
    const float jump_room = 3.0f * error + 0.05f * max(there.x, before.x) + 5e-4f + 0.5f * spread.x;
    const float jump = saturate((step_ - jump_room) / jump_room);
    m.taken = max(jump, 1.0f / min(was.frames + 1.0f, rt_lasts(kRtFastFrames, rate)));
    m.fast = lerp(was.fast, about, m.taken);
    const float3 slow = rt_perceive(was.slow), fast = rt_perceive(m.fast);
    const float room = error + 0.03f * max(fast.x, slow.x) + 3e-4f + 0.2f * spread.x;
    const float room_co = error + 0.06f * max(fast.x, slow.x) + 6e-4f + 0.4f * spread.y;
    const float room_cg = error + 0.06f * max(fast.x, slow.x) + 6e-4f + 0.4f * spread.z;
    const float gap = max((abs(fast.x - slow.x) - room) / room,
                          max((abs(fast.y - slow.y) - room_co) / room_co, (abs(fast.z - slow.z) - room_cg) / room_cg));
    changed = max(saturate(gap), jump);
    float3 kept = was.slow;
    {
        // Within the fast average's own noise of it, whole; then softly within the 3 x 3's spread of its mean, all three channels.
        float3 held = float3(clamp(slow.x, fast.x - room, fast.x + room), clamp(slow.y, fast.y - room_co, fast.y + room_co),
                             clamp(slow.z, fast.z - room_cg, fast.z + room_cg));
        const float wide = kRtBoxSpreads * sqrt(was.spread * was.spread + spread.x * spread.x) + 1e-4f;
        const float3 boxed = float3(rt_box(held.x, mean.x, fast.x, wide), rt_box(held.y, mean.y, fast.y, wide + kRtBoxSpreads * spread.y),
                                    rt_box(held.z, mean.z, fast.z, wide + kRtBoxSpreads * spread.z));
        held = lerp(held, boxed, max(changed, kRtBoxSoft));
        if (rt_apart(held, slow) > 1e-5f) {
            kept = rt_unperceive(held);
        }
    }
    kept = lerp(kept, m.fast, changed);
    // The age counts on to kRtYoungFrames where less is asked: a pixel of a steady light is not a new one (rt_denoise_blur.hlsl).
    const float asked = rt_frames_asked(spread, was.spread, mean.x, rate);
    m.frames = min(lerp(was.frames, min(was.frames, kRtFreshFrames), changed) + 1.0f, min(max(asked, kRtYoungFrames), most));
    m.slow = lerp(kept, now, 1.0f / max(max(min(m.frames, asked), min(was.stands * (1.0f - changed) + 1.0f, most)), 1.0f));
    m.stands = 0.0f;
    const float strays = min(abs(there.x - before.x), min(3.0f * error + 0.004f, rt_noise_most(spread, mean.x)));
    const float next = sqrt(max(lerp(was.spread * was.spread, strays * strays, 1.0f / min(was.frames + 1.0f, rt_lasts(kRtSpreadFrames, rate))), 0.0f));
    m.spread = lerp(next, spread.x / 3.0f, changed);
    return m;
}
// How far a signal's shown light went in this frame where it is sure to be another (`changed`), 0 to 1: nothing under kRtWentLeast, whole from kRtWentWhole
// on, a light that halves or doubles (perceived). The upscalers' reactive mask takes it (rt_reactive.hlsl): a memory follows a light that changes slowly by
// itself, and a mark for all of a step that small threw the upscaler's history away wherever the light still settled, twice the unrest there was.
static const float kRtWentLeast = 0.1f, kRtWentWhole = 1.0f;
float rt_light_went(float3 slow, float3 was, float changed) {
    return saturate(changed) * saturate((rt_apart(rt_perceive(slow), rt_perceive(was)) - kRtWentLeast) / (kRtWentWhole - kRtWentLeast));
}

// The same, or a first memory where nothing is behind the pixel.
RtMemory rt_remember(RtMemory was, float3 now, float3 about, float3 mean, float3 spread, float most, float rate, RT_OUT(float) changed) {
    RtMemory m = was;
    changed = 0.0f;
    if (was.frames >= 0.5f) {
        m = rt_followed(was, now, about, mean, spread, most, rate, changed);
    } else {
        m.slow = now;
        m.fast = about;
        m.frames = 1.0f;
        m.spread = 0.5f * spread.x;
        m.stands = 0.0f;
        m.taken = 1.0f;
    }
    return m;
}

// ---- A spike: the most a ray may bring where one brings `usual`: kRtOutlier more of log(headroom + usual), headroom - 1 more again.
// The headroom is a white's worth down to kRtOutlierFloor, a thousandth of white, as the usual light falls to none (the air's froxels:
// rt_volume.hlsl; the clear layer: rt_clear_time.hlsl).
static const float kRtOutlier = 1.1f, kRtOutlierFloor = 0.001f, kRtOutlierDark = 4.0f;
float rt_outlier(float usual) {
    const float u = max(usual, 0.0f), headroom = clamp(kRtOutlierDark * u, kRtOutlierFloor, 1.0f);
    return (u + headroom) * exp(kRtOutlier) - headroom;
}

// ---- What a mirror's pixel shows now against what it showed (rt_denoise_preblur.hlsl): how surely another thing's image, 0 to 1. `hit` how far this
// frame's rays went and `held` how far the image stood: nearer or farther by half again is another thing, by as much as the lobe shows one thing at
// a time. Mario's image had gone from a floor and its way was let go by 15 % a frame: his colours stood where the wall's image was read by his way.
float rt_other_image(float rough, float hit, float held) {
    return (1.0f - smoothstep(0.12f, 0.35f, rough)) * saturate(2.0f * max(hit / held, held / hit) - 3.0f);
}

// ---- Two lights fused into one signal: how far off what brings it stands, by how much of the light each is.
float rt_fused_hit(float light_a, float hit_a, float light_b, float hit_b) {
    return (light_a * hit_a + light_b * hit_b) / max(light_a + light_b, 1e-6f);
}

// ---- The blur over space (rt_denoise_blur.hlsl).
// The diffuse disc's radius, pixels: as far as the light's source is off the surface, a tight contact's kRtDiffuseLeast and a far bounce's kRtDiffuseMost
// (`share`, 0 to 1: what the first pass keeps of it, even steps of its logarithm); `noise` how much noise is left there, 0 to 1.
static const float kRtDiffuseLeast = 4.0f, kRtDiffuseMost = 40.0f, kRtSpecularMost = 28.0f;
static const float kRtDiffuseDoublings = 3.3219281f;  // log2(kRtDiffuseMost / kRtDiffuseLeast)
// `hit` how far off the source is, `pixel` a pixel's size at the surface.
float rt_diffuse_share(float hit, float pixel) {
    return saturate(log2(max(0.15f * hit / max(pixel, 1e-6f), 1e-3f) / kRtDiffuseLeast) / kRtDiffuseDoublings);
}
float rt_diffuse_radius(float share, float noise) {
    return lerp(kRtDiffuseLeast, kRtDiffuseLeast * exp2(share * kRtDiffuseDoublings), saturate(noise));
}
// How wide the penumbra is that a round lamp of radius `size`, `away` from the surface, throws from an edge `stopped` along the way to it.
float rt_penumbra(float size, float stopped, float away) {
    return max(2.0f * size * stopped / max(away - stopped, 0.05f * away), 0.1f);
}
// The specular disc's: the footprint of the GGX lobe at the image, seen from the eye, and never past kRtSpecularMost: a mirror's under
// two pixels, a brushed metal's wide.
float rt_specular_radius(float rough, float away, float hit, float pixel, float noise) {
    const float lobe = rough * rough * hit / ((away + hit) * max(pixel, 1e-6f));
    const float most = lerp(1.5f, kRtSpecularMost, smoothstep(0.03f, 0.2f, rough));
    return min(0.5f * lobe, most) * lerp(0.35f, 1.0f, saturate(noise));
}
// The first pass's disc over the raw rays (rt_denoise_preblur.hlsl), pixels: whole from a roughness of 0.3 on, and as far as the lobe's own footprint
// where a ray went `hit`. By the roughness alone no pixel beside its own counted under 0.12, though the lobe of a polished dark metal is many
// pixels wide where it meets the room: one ray's grain went into the memory as it was. A mirror's is under a pixel, and it keeps its own.
static const float kRtFirstReach = 3.5f;
float rt_first_reach(float rough, float away, float hit, float pixel) {
    return max(kRtFirstReach * smoothstep(0.03f, 0.3f, rough), min(rt_specular_radius(rough, away, hit, pixel, 1.0f), kRtFirstReach));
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
// How far a disc of `radius` goes across a bend of `curve` before the surface has turned by `room` (radians), and no less than a pixel (`wide`).
float rt_across_bend(float radius, float curve, float room, float wide) {
    return curve > 0.0f ? min(radius, max(room / curve, wide)) : radius;
}
// How much of a neighbour facing `facing` (the two normals' dot) a diffuse light takes: whole on a flat, falling round a curve, none
// from 60 degrees on: a ring's or a glove's curve is one surface, a wall's corner is two.
float rt_diffuse_facing(float facing) {
    const float t = saturate((facing - 0.5f) / 0.5f);
    return t * t;
}
// The same for a reflection: a lobe's own width, and no less than the normals can say.
float rt_specular_facing(float facing, float rough) {
    const float turn = sqrt(max(2.0f - 2.0f * facing, 0.0f)), lobe = 0.035f + 1.5f * rough * rough;
    const float t = saturate(1.0f - turn / lobe);
    return t * (2.0f - t);
}
// The deviation of an average of `frames` whose frames stray by `spread`, each `held` for so many: a light kept by a reservoir is the same
// sample frame after frame (for as many seconds at any `rate`), and thirty frames of it say no more than a few. Taken for thirty, the specks a still view keeps were
// thought to be the picture, and the blur left them.
static const float kRtHeldDiffuse = 8.0f, kRtHeldSpecular = 4.0f;
float rt_noise_root(float frames, float held, float rate) {
    return sqrt(max(min(2.0f * frames - 1.0f, 2.0f * rt_lasts(kRtSlowFrames, rate)) / rt_lasts(held, rate), 1.0f));
}
float rt_noise_left(float spread, float frames, float held, float rate) {
    return spread / rt_noise_root(frames, held, rate);
}
// The spread of nine pixels about a smooth slope through them, from their variance about their mean and the slope (`across`, `down`: a
// pixel's step): what of it is grain. A highlight's flank, a penumbra, taken for noise, was blurred by a turning disc, which laid its own
// grain there. (4 / 3: what a slope laid through nine takes of pure noise.)
float rt_grain(float variance, float across, float down) {
    return sqrt(max(variance - (across * across + down * down) * (2.0f / 3.0f), 0.0f) * (4.0f / 3.0f));
}
// How much of a neighbour's lobe a lobe is, by their roughnesses: a polished ring takes nothing of the dull plate behind it.
float rt_lobes_alike(float rough, float other) {
    return saturate(1.0f - 8.0f * abs(other - rough));
}
// How much a tap `apart` (rt_apart) from the pixel weighs where noise of `left` is what parts them; `light` the pixel's perceived luma.
float rt_light_weight(float apart, float left, float light) {
    const float t = apart / (3.0f * left + 0.02f * light + 1e-4f);
    return exp(-t * t);
}

// ---- Whether the light has changed, told without a ray (rt_denoise_temporal.hlsl): how sure the memory is, 0 to 1, by what its two averages say.
// Over the pixels of the 3 x 3 on the pixel's own surface (its item, its facing, its plane) the mean of the fast averages stands against the mean of the slow
// ones. The same pixels are in both, so an edge, a corner or the picture's border parts them by nothing; under kRtChangeVotes of them nothing has changed.
// What noise parts them by is known: how far such a mean strays from frame to frame, `spread` as the memory has found it and at the least the nine's own `grain`,
// by what is left of it after the frames behind each (rt_noise_left). A step strays too, for as long as the fast average is on its way: kRtChangeShare of what
// parts the two is taken out of the spread, or a step of a tenth made itself so much room that it was never told.
// Under kRtChangeLeast of that room the memory is sure, from kRtChangeWhole on it is not: at 1.3 and 1.7 the light of Cannon Fleet's turning flames was told too
// late (12.8 % of the picture off by over 8 after a run, 11.7 % so), and a standing picture's grain is the same within a hundredth. rt_followed answers a step past the noise in the
// frame it comes, and holds the slow average within its own room of the fast one: this tells the smaller change of a quiet light, which stays inside that
// room for as long as the memory is. Sure, the memory holds all of its frames, else no more than kRtMovingFrames.
static const float kRtMovingFrames = 5.0f, kRtChangeVotes = 5.0f;
static const float kRtChangeLeast = 0.6f, kRtChangeWhole = 0.8f, kRtChangeLight = 0.004f, kRtChangeDark = 2e-4f, kRtChangeShare = 0.5f;
float rt_sure(float3 fast, float3 slow, float votes, float spread, float grain, float frames, float held, float rate) {
    const float3 lately = rt_perceive(fast), long_ = rt_perceive(slow);
    const float gap = rt_apart(lately, long_), step_ = kRtChangeShare * gap, strays = max(sqrt(max(spread * spread - step_ * step_, 0.0f)), grain);
    const float quick = rt_noise_left(strays, min(frames, rt_lasts(kRtFastFrames, rate)), held, rate), settled = rt_noise_left(strays, frames, held, rate);
    const float room = sqrt(quick * quick + settled * settled) + kRtChangeLight * max(lately.x, long_.x) + kRtChangeDark;
    return votes < kRtChangeVotes ? 1.0f : 1.0f - saturate((gap / room - kRtChangeLeast) / (kRtChangeWhole - kRtChangeLeast));
}
float rt_frames_sure(float most, float sure, float rate) {
    return lerp(min(most, rt_lasts(kRtMovingFrames, rate)), most, saturate(sure));
}
// ---- A thing that changes by itself (rt_frame.hlsli kItemChanges: a lamp that pulses, a picture that runs over its surface): its light is another in every
// frame, and no test of the averages tells that from noise in time. What it shows, and what a mirror shows of it, is remembered for this many frames.
static const float kRtChangingFrames = 7.0f;
// By how many of the rays about the pixel met such a thing (`share`): whole from a quarter of them on.
float rt_frames_changing(float most, float share, float rate) {
    return lerp(most, min(most, rt_lasts(kRtChangingFrames, rate)), saturate(4.0f * share));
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

// ---- A shadow's history (rt_sun_time.hlsl): each ray a coin toss, lit or not.
static const float kRtSunFrames = 20.0f;  // the most it holds, at 60 pictures a second
// The share `mean` of `tosses` that came up lit, off by this much as a rule: never 0, for tosses that all fell one way may
// still hide a seldom one (the mean drawn toward a half by two more tosses, Agresti and Coull).
float rt_toss_error(float mean, float tosses) {
    const float n = max(tosses, 1.0f);
    const float p = (mean * n + 1.0f) / (n + 2.0f);
    return sqrt(p * (1.0f - p) / n);
}
// How far the history about a pixel (`was`, the mean of its surface's taps) has fallen behind the rays there now (`now`, the
// same taps' mean of `tosses` rays): 0 while they agree within kRtTossSure of the rays' own errors, 1 from kRtTossGone. One
// ray's miss never says so, 25 taps together do: a shadow that has moved on.
static const float kRtTossSure = 2.0f, kRtTossGone = 5.0f;
float rt_toss_moved(float was, float now, float tosses) {
    return saturate((abs(was - now) / rt_toss_error(now, tosses) - kRtTossSure) / (kRtTossGone - kRtTossSure));
}
// How far a history of `frames` that has lately changed goes to the rays' own answer where all of them agree (`spread` none): whole up to
// kRtToldFrames, not at all a frame later (longer, and a still shadow's thin edge lost the few rays that cross it). Only an old history can say that a ray in thirty finds another light; a young one
// was what the edge left as it passed, and held within the rays' error it stayed in the new shadow as a grey floor, a ring for
// each step the edge had taken.
static const float kRtToldFrames = 4.0f;
float rt_toss_told(float spread, float frames) {
    return spread < 1e-3f ? 1.0f - saturate((frames - kRtToldFrames) / (0.25f * kRtToldFrames)) : 0.0f;
}
// Light that fades bit by bit (a walking leg turning into shade) falls under the rays' error before it is gone, and then nothing says it
// moved: a V of 0.002 to 0.1 stayed for half a second where no ray of a thousand sees the sun, and skin, whose curve lifts the faintest light
// (pbr_scattered_shadow), showed it as brown bars. What tells it from a still shadow's thin edge is how many rays have missed in a row:
// kRtDarkRays do so one time in 60 where a fiftieth of the sun is seen, and always in full shade.
static const float kRtDarkRays = 200.0f, kRtDarkStep = 12.5f;
float rt_dark_run(float run, float tosses, bool dark) {
    return dark ? min(run + floor(tosses / kRtDarkStep), kRtDarkRays / kRtDarkStep) : 0.0f;
}
bool rt_dark_gone(float run) {
    return run >= kRtDarkRays / kRtDarkStep;
}
// The age (0 to 1: the share of the most it holds) and the run (0 to 16) in one half float between 0 and 1: 1 + the age's 62 steps + 64 of
// the run's, of 2048, each of which a half float holds whole. 0 is no history. Kept as age + 2 run, past 32 a half float's steps were a
// thirty-second, and the age of a shadow long dark was lost to them.
float rt_age_with(float age, float run) {
    return (1.0f + floor(saturate(age) * 62.0f + 0.5f) + 64.0f * run) / 2048.0f;
}
float rt_age_run(float kept) {
    return floor(kept * 32.0f);
}
float rt_age_of(float kept) {
    return max(kept * 2048.0f - 64.0f * rt_age_run(kept) - 1.0f, 0.0f) / 62.0f;
}
// Whether a pixel whose history holds `was` (under 0: none) is worth two tosses this frame (Ultra's: rt_sun.hlsl): in a penumbra or a
// tint. Where every ray of many frames fell one way a second one falls the same way. By the history alone, never by this frame's
// first toss: the two then bring the same light on average.
static const float kRtTossSettled = 0.004f;
bool rt_toss_twice(float was) {
    return was < 0.0f || (was > kRtTossSettled && was < 1.0f - kRtTossSettled);
}
// The frames a shadow's history may hold once it has moved so far: `most`, down to kRtMovedFrames at this `rate`.
static const float kRtMovedFrames = 4.0f;
// How much of that a surface asks for by its own move (`pixels` a frame, past what the eye's move explains): a walking body carries a shadow
// that moves on it, so its history is short before any ray has told of a change: 0 under an eighth of a pixel, 1 from half of one.
float rt_moves_itself(float pixels) {
    return saturate((pixels - 0.125f) / 0.375f);
}
float rt_moved_frames(float most, float moved, float rate) {
    return lerp(most, min(rt_lasts(kRtMovedFrames, rate), most), moved);
}

// ---- A mirror image's place.
// The frames held of a mirror image that slides over its surface, `slide` pixels a frame. Where it stood is told by its ray's length and the surface's bend,
// and nearly right is not right: on the Observatory's gold and Cannon Fleet's tiles what was taken from beside it, again each frame, drew streaks and
// blots. So a mirror and a polished metal hold one while it slides, and the last pass steadies them by half of what was shown (rt_denoise_blur.hlsl `steadied`). By
// four frames the gold trailed: 9.2 % of the Observatory off by over 8 after a turn against 7.1 %, Cannon Fleet 13.5 % against 12.3 %, and the grain was the same. A
// wide one keeps a few more (NRD and FidelityFX cap a mirror's memory alike). It falls smoothly with the slide: no place where one history is dropped for another.
// `rate` as rt_lasts.
static const float kRtSlidingSmooth = 1.0f, kRtSlidingWide = 8.0f;
float rt_frames_sliding(float frames, float slide, float rough, float rate) {
    const float held = rt_lasts(lerp(kRtSlidingSmooth, kRtSlidingWide, smoothstep(0.25f, 0.7f, rough)), rate);
    return lerp(frames, min(frames, held), smoothstep(0.1f, 1.0f, slide * rate));
}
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
