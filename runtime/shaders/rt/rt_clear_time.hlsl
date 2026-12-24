// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The clear layer's filter over time: the colour of water, glass, ice, bubbles and crystals (rt_clear.hlsl: one ray of
// each light a pixel and frame, its stipple plain on shallow water and on a bubble's film) averaged with what the same
// surface point showed in the frames before, found by where it was (the clear layer's motion) and taken only where the
// pixel there was the same item at the same depth (its guide's: a moving edge, a bubble that pops, leaves no trail).
// Water shows two pictures and neither lies on it: the bed, which slides under the surface as the eye goes by, and the sky and shore it mirrors, which go with
// the eye. Each is looked for where the eye saw it a frame ago (rt_rr_motion.hlsl rr_seen_through; the mirror's as every reflection's, denoise_bent), and the
// two memories count by the water's mirror share there (rr_layer_share). By the surface's own motion both trailed behind a moving eye. A fall and foam
// show themselves and go by their own motion, as glass and crystals do.
// What is averaged is light: the tone is laid on the average, at the end (g_shown), not on each frame's
// one ray. Averaged after them, a glint's thousand counted as one, and water and crystal read darker the noisier they were.
// The history is held inside what this frame shows over three by three pixels of the same item and face (kFacetAgree), their mean give or
// take 1.25 of their spread, so a wave's or a moving reflection's change is taken at once; the pixel's own ray does not widen
// that. A spike is first brought down to what a ray brings there (rt_outlier).
// The frames it holds are counted: a pixel just come into view is the mean of its face about it for the most part, then takes a
// half, a third, as its frames come, where a fixed eighth kept its first ray's grain in it for as many frames. It holds eight where the picture in it stands,
// two or three where waves, falling water or the eye's own way move it (rt_clear_frames): eight showed each wave where it had been. The cover (a) is this frame's: the renderer draws rgb over the scene by
// it (RenderCore::rt_clear_over), so an edge stays where it is.
// Below High the clear layer is traced on a checkerboard (rt_checker.hlsli): a pixel it left out this frame is first
// filled from its four neighbours that were traced, those of its item at its depth (an edge's other side is never
// blended in), and then averaged with its history as a traced one is; with those at a cover of 0 (its surface hidden
// there: the ground in front), the history alone holds it, or it stays uncovered. A pixel left out with no traced
// neighbour of its surface is traced as well (rt_checker_lone): it is never filled from another surface.
// Where another denoiser takes the layer too (g_more.z bit 2048) nothing is averaged here: it is handed this frame's rays, and a pixel left out the same mean of
// its neighbours. A mirrored and a bent way are no lobe's, so what stands between two of them is between their lights: by one neighbour's ray whole the sea lagged
// behind a turn (Beach Bowl: 7.1 % of the picture off by over 8 when it ends, 4.3 % by the mean).
#include "rt_common.hlsli"
#include "rt_tone.hlsli"
#include "rt_same_surface.hlsli"
#include "rt_history.hlsli"
#include "rt_checker.hlsli"
#include "rt_clear_tiles.hlsli"
#include "rt_counters.hlsli"
#include "rt_denoise_common.hlsli"  // denoise_bent
#include "rt_rr_motion.hlsli"

Texture2D<float4> g_clear : register(t9);         // rt_clear.hlsl: rgb light, a the cover
Texture2D<float4> g_history : register(t10);      // the frame before's g_out
Texture2D<float4> g_guide : register(t11);        // the clear layer's surfaces: r the distance, g b the item, a the normal
Texture2D<float4> g_guide_before : register(t12);
Texture2D<float4> g_motion : register(t13);       // xy the move in pixels, z the distance before (0: not known)
Texture2D<float4> g_normals : register(t14);      // rg how the surface faces, its waves too, b a without the small ones (octahedral)
Texture2D<float4> g_material : register(t15);     // r the roughness
Texture2D<float> g_mirror_way : register(t16);    // how far the mirror's ray went to what it shows, in the guide's units; 0: it met the sky, or none went (rt_clear.hlsl)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);    // rgb light over time, a the frames held and the cover (clear_pack)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_shown : register(u1);  // as the renderer draws it: toned, fogged, a this frame's cover
// Pass constants: g_pass.y the checkerboard (rt_checker.hlsli); g_pass.w 1: the clear layer ran the frame before (its
// history and guide hold it).

// The light of a ray that does meet a light here, as a rule: the squares' sum over the light's (a light one ray in forty meets at forty
// times the mean is forty by this, not one), from the rays about the pixel, or the history's own light, the larger.
float ray_light(float first, float square, float was) {
    return max(first > 1e-6f ? square / first : 0.0f, max(was, 0.0f));
}

float rt_luma(float3 c) {
    return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

// The frames held and the cover (0 to 1) in one half float: 2 n + cover; 0 where nothing covers.
float clear_pack(float frames, float cover) {
    return cover > 0.0f ? 2.0f * floor(max(frames, 1.0f)) + saturate(cover) : 0.0f;
}
float2 clear_unpack(float a) {  // frames, cover
    const float n = floor(0.5f * a);
    return a > 0.0f ? float2(n, a - 2.0f * n) : float2(0.0f, 0.0f);
}

// The pixel's results: its light and cover, and the picture of them, toned.
void put(uint3 id, float4 guide, float3 light, float frames, float cover) {
    g_out[id.xy] = rt_finite(float4(light, clear_pack(frames, cover)));
    const uint view = g_more.z >> 16u & 7u;  // a developer's view: as rt_clear.hlsl wrote it (1)
    const float3 shown = view == 1u ? light : rt_tone(light);
    g_shown[id.xy] = rt_finite(float4(cover > 0.0f ? shown : float3(0.0f, 0.0f, 0.0f), cover));
}

bool same_item(float4 guide, float4 other) {
    return other.a != 0.0f && other.g == guide.g && other.b == guide.b;
}

// A pixel the checkerboard left out: the mean of its traced neighbours on its surface (left, right, up, down), each by
// how near its distance is; a 0 cover where those are uncovered (its surface hidden there). `own`: one of them is on its
// surface (a pixel left out with none is traced: rt_checker_lone).
float4 filled(int2 pixel, float4 guide, uint width, uint height, out bool own) {
    own = false;
    const int2 sides[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float weight = 0.0f;
    for (int i = 0; i < 4; ++i) {
        const int2 at = pixel + sides[i];
        if (at.x < 0 || at.y < 0 || at.x >= int(width) || at.y >= int(height)) {
            continue;
        }
        const float4 other = g_guide.Load(int3(at, 0));
        if (!rt_checker_same_surface(guide, other)) {
            continue;
        }
        own = true;
        const float4 near = g_clear.Load(int3(at, 0));
        if (near.a <= 0.0f) {
            continue;
        }
        const float w = 1.0f / (1.0f + abs(other.r - guide.r));
        sum += near * w;
        weight += w;
    }
    return weight > 0.0f ? sum / weight : float4(0.0f, 0.0f, 0.0f, 0.0f);
}

// ---- Where in the frame before a pixel's light is looked for, and what is taken there.
struct Place {
    float2 at;      // pixels
    float share;    // how much of the pixel's light it speaks for
    uint taken;     // which of the four pixels about it showed the pixel's surface
    bool sheet;     // a water's, known by its sheet through `on` (rr_on_water)
    float3 on, normal;  // the surface then, in its eye's space
    float away;
};
// Whether the frame before's pixel showed the place's surface.
bool shows_place(int2 at, int2 size, float4 guide, Place p) {
    bool shows = false;
    if (all(at >= 0) && all(at < size)) {
        const float4 before = g_guide_before.Load(int3(at, 0));
        const float3 faces = rt_unpack_normal(before.a);
        shows = same_item(guide, before) && (p.sheet ? rr_on_water(rt_eye_ray(g_ray_before, float2(at) + 0.5f) * before.r, faces, p.on, p.normal, p.away)
                                                     : abs(before.r - p.away) < 0.02f * p.away + 1.0f && dot(faces, p.normal) >= kFacetAgree);
    }
    return shows;
}
uint shows_four(int2 size, float4 guide, Place p) {
    const int2 corner = int2(floor(p.at - 0.5f));
    uint taken = 0u;
    [unroll] for (int tap = 0; tap < 4; ++tap) {
        taken |= shows_place(corner + int2(tap & 1, tap >> 1), size, guide, p) ? 1u << uint(tap) : 0u;
    }
    return taken;
}

// What the four pixels about a place held, summed by their shares. The light is read by a cubic of twelve where all four showed the surface (the scheme of
// rt_denoise_temporal.hlsl memory_at): the eight round them are tested too, the pixel beside it standing for one that showed another, and the answer stays
// within the four's own range. By a straight mix each frame of a moving picture softened the waves and a crystal's edges a little more.
static const int2 kRound[8] = {int2(0, -1), int2(1, -1), int2(-1, 0), int2(2, 0), int2(-1, 1), int2(2, 1), int2(0, 2), int2(1, 2)};
struct Held {
    float3 light;
    float weight, cover, frames;
};
void held_add(inout Held h, Place p, int2 size, float4 guide) {
    const float2 centre = p.at - 0.5f, corner = floor(centre), part = centre - corner;
    float3 inner[4], light = float3(0.0f, 0.0f, 0.0f), least = float3(1.0e9f, 1.0e9f, 1.0e9f), most = light;
    float weight = 0.0f;
    uint covered = 0u;
    [unroll] for (int tap = 0; tap < 4; ++tap) {
        const int2 offset = int2(tap & 1, tap >> 1);
        inner[tap] = float3(0.0f, 0.0f, 0.0f);
        [branch] if ((p.taken >> uint(tap) & 1u) != 0u) {
            const float w = (offset.x != 0 ? part.x : 1.0f - part.x) * (offset.y != 0 ? part.y : 1.0f - part.y);
            const float4 before = g_history.Load(int3(int2(corner) + offset, 0));
            const float2 held = clear_unpack(before.a);
            inner[tap] = before.rgb;
            least = min(least, before.rgb);
            most = max(most, before.rgb);
            light += before.rgb * w;
            h.cover += held.y * w * p.share;
            h.frames += held.x * w * p.share;
            weight += w;
            covered |= before.a > 0.0f ? 1u << uint(tap) : 0u;
        }
    }
    [branch] if (covered == 15u && any(part > 0.02f) && any(part < 0.98f)) {
        const float4 across = rt_cubic(part.x), down = rt_cubic(part.y);
        float3 sum = float3(0.0f, 0.0f, 0.0f);
        float shares = 0.0f;
        [unroll] for (int k = 0; k < 4; ++k) {
            const float w = across[(k & 1) + 1] * down[(k >> 1) + 1];
            sum += inner[k] * w;
            shares += w;
        }
        [unroll] for (int o = 0; o < 8; ++o) {
            const int2 offset = kRound[o], own = clamp(offset, 0, 1), at = int2(corner) + offset;
            float4 before = float4(inner[own.y * 2 + own.x], 1.0f);
            [branch] if (shows_place(at, size, guide, p)) {
                const float4 there = g_history.Load(int3(at, 0));
                before = there.a > 0.0f ? there : before;
            }
            const float w = across[offset.x + 1] * down[offset.y + 1];
            sum += before.rgb * w;
            shares += w;
        }
        light = clamp(sum / shares, least, most) * weight;
    }
    h.light += light * p.share;
    h.weight += weight * p.share;
}

// Where the frame before saw a thing the eye sees along `look`, `way` past the surface: what stands there, or a flat mirror's image (else `own`).
float2 far_place(float3 on, float3 look, float way, float2 own) {
    float2 at;
    return rr_seen_before(g_ray_before, rr_before(g_before[0], g_before[1], g_before[2], on + look * way), at) ? at : own;
}
// How far off what the water mirrors at a pixel stands. One left out this frame (`skipped`: nothing was written there) takes a traced neighbour's of its surface.
float mirrored_way(int2 pixel, float4 guide, int2 size, bool skipped) {
    float way = skipped ? 0.0f : g_mirror_way.Load(int3(pixel, 0));
    [branch] if (skipped) {
        const int2 sides[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
        [unroll] for (int i = 0; i < 4; ++i) {
            const int2 at = pixel + sides[i];
            if (!(way > 0.0f) && all(at >= 0) && all(at < size) && rt_checker_same_surface(guide, g_guide.Load(int3(at, 0)))) {
                way = g_mirror_way.Load(int3(at, 0));
            }
        }
    }
    return way > 0.0f ? way : kRrFarImage;
}
// How far what glass, ice or a crystal shows slid over it since the frame before (rt_clear_frames): what stands far off, by how sharp an image its faces hold.
float glass_slides(int2 pixel, float4 guide, float4 motion) {
    const float2 centre = float2(pixel) + 0.5f, own = centre + motion.xy;
    const float3 on = rt_eye_ray(g_ray, centre) * guide.r;
    return distance(far_place(on, normalize(on), kRrFarImage, own), own) * rr_mirror_share(g_material.Load(int3(pixel, 0)).r) * rt_history_scale();
}

// Where the frame before showed what a pixel of water shows: `under` the bed's picture, `over` the mirror's, each by its share of the light. Returns how far
// it slides over the water in ways the two do not follow (rt_clear_frames): by the waves' lean, which throws the mirror's picture twice as far and the bed's by a
// quarter of its depth.
float water_places(int2 pixel, float4 guide, float4 motion, int2 size, bool skipped, inout Place under, inout Place over) {
    const float2 centre = float2(pixel) + 0.5f, own = centre + motion.xy;
    const float3 on = rt_eye_ray(g_ray, centre) * guide.r, look = normalize(on);
    const float4 faces = g_normals.Load(int3(pixel, 0));
    float3 waves = rt_unoct(faces.rg), level = rt_unoct(faces.ba);
    waves = dot(waves, look) < 0.0f ? waves : waves * -1.0f;
    level = dot(level, look) < 0.0f ? level : level * -1.0f;
    const float3 on_then = rt_eye_ray(g_ray_before, own) * motion.z, level_then = rt_normal_before(level);
    // From under the water its face is all window: what it throws back is not in the picture (rt_clear.hlsl).
    const bool below = rt_eye_under();
    over.share = below ? 0.0f : rr_layer_share(0.02f + 0.98f * pow(1.0f - saturate(-dot(waves, look)), 5.0f));
    under.share = 1.0f - over.share;
    under.at = own;
    over.at = own;
    float beneath = 0.0f;
    // The bed: the ground drawn there, or nothing as far down as a look goes; its picture as deep as the light the water lets by has come from.
    [branch] if (under.share > 0.0f) {
        const float3 bed = place_at(pixel);
        const float deep = bed.z < 0.0f ? max(dot(on - bed, level), 0.0f) : kWaterLongestLook;
        const float3 clear = below ? float3(1.0f, 1.0f, 1.0f) : rt_water_view(deep / max(-dot(look, level), 0.1f));
        const float ior = below ? 1.0f / kShadeIorWater : kShadeIorWater;
        beneath = rr_light_deep(deep, max(clear.r, max(clear.g, clear.b)));
        bool through;
        const float3 seen = rr_seen_under(on, look, level, beneath, ior, through);
        const float3 down = seen - on, beside = down - level * dot(down, level);
        float2 at;
        if (through && rr_seen_before(g_ray_before, rr_seen_through(on_then, level_then, rr_before(g_before[0], g_before[1], g_before[2], seen), ior, length(beside)), at)) {
            under.at = at;
        }
    }
    // The mirror: its picture stands as far off as its ray went; the waves' own bend draws it to them (a ripple holds the sky's picture in itself).
    [branch] if (over.share > 0.0f) {
        const float rough = g_material.Load(int3(pixel, 0)).r, way = mirrored_way(pixel, guide, size, skipped);
        const float3 seen = rr_before(g_before[0], g_before[1], g_before[2], on + reflect(look, waves) * way);
        const float2 flat = far_place(on, look, way, own) - own;
        const float2 bent = flat + denoise_bent(g_guide, g_normals, pixel, guide, size, waves, rt_normal_before(waves), on_then, seen,
                                                rt_lobe_tells(rough, way, rt_lasts(kRtClearFrames, rt_history_scale())));
        // In a trough near its focus the picture runs off without end: no farther than twice a flat water's.
        const float most = 2.0f * length(flat) + 1.0f;
        over.at = own + bent * min(1.0f, most / max(length(bent), 1e-6f)) * rr_mirror_share(rough);
    }
    const float slides = distance(waves, level) * lerp(0.25f * beneath / length(on), 2.0f, over.share) / abs(g_ray.x);
    under.sheet = true;
    under.on = on_then;
    under.normal = level_then;
    under.away = motion.z;
    over.sheet = true;
    over.on = on_then;
    over.normal = level_then;
    over.away = motion.z;
    under.taken = under.share > 0.0f ? shows_four(size, guide, under) : 0u;
    over.taken = over.share > 0.0f ? shows_four(size, guide, over) : 0u;
    return slides;
}

// On the tiles that hold any of the layer, and those that did the frame before (rt_primary_vis.hlsl held_before): there it leaves the picture empty.
[numthreads(8, 8, 1)]
void main(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID) {
    const uint3 id = clear_tile_thread(kTilesAny, group.xy, local.xy, false);
    uint width, height;
    g_out.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int2 pixel = int2(id.xy);
    const float4 guide = g_guide.Load(int3(pixel, 0));
    // Left out this frame, and not traced as a lone one (rt_checker_lone: rt_transmit.hlsl and rt_clear.hlsl wrote it).
    const bool skipped = rt_checker_skipped(id.xy) && !rt_checker_lone(pixel, g_guide, width, height);
    // Left out, and behind what is drawn there: uncovered, as a traced one is. By its history alone the water stood on for a frame at every
    // second pixel of a body that had moved in front of it, a dotted rim (a Luma before the Observatory's fall, 12-23).
    const bool hidden = skipped && guide.a != 0.0f && rt_clear_hidden(pixel, guide.r);
    bool own = !skipped;  // what the pixel shows is its surface's own (traced, or a traced neighbour of it met)
    const float3 normal = rt_unpack_normal(guide.a);
    const float4 raw = guide.a == 0.0f || hidden ? float4(0.0f, 0.0f, 0.0f, 0.0f)  // no clear surface, and off the layer's tiles nothing written
                       : !skipped      ? g_clear.Load(int3(pixel, 0)) : filled(pixel, guide, width, height, own);
    if ((raw.a <= 0.0f && (!skipped || hidden)) || guide.a == 0.0f || (g_more.z & 2048u) != 0u) {  // nothing clear here, or raw signals
        put(id, guide, raw.rgb, 1.0f, raw.a);
        return;
    }
    // This frame's traced neighbours of the same item and face: their mean and spread.
    float3 first = float3(0.0f, 0.0f, 0.0f), square = first;
    float taps = 0.0f, lum_first = 0.0f, lum_square = 0.0f;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            if (x == 0 && y == 0) {
                continue;
            }
            const int2 at = clamp(pixel + int2(x, y), int2(0, 0), int2(width, height) - 1);
            // Its item's, on its face (kFacetAgree: a crystal's next facet mirrors another way). A lone one too.
            const float4 other = g_guide.Load(int3(at, 0));
            if (rt_checker_skipped(uint2(at)) || !same_item(guide, other) || dot(normal, rt_unpack_normal(other.a)) < kFacetAgree) {
                continue;
            }
            const float4 near = g_clear.Load(int3(at, 0));
            if (near.a <= 0.0f) {
                continue;
            }
            first += near.rgb;
            square += near.rgb * near.rgb;
            const float lum = rt_luma(near.rgb);
            lum_first += lum;
            lum_square += lum * lum;
            taps += 1.0f;
        }
    }
    const uint in_item = g_item_map.Load(int3(pixel, 0)).x;
    const uint klass = in_item != 0u ? g_items.Load(g_at.x + (in_item - 1u) * kItemBytes + 44u) & 255u : 0u;
    const int2 size = int2(width, height);
    Held was_held = (Held)0;
    float slides = kRtSlidesWhole;  // a fall and foam run by themselves
    if (rt_history() && g_pass.w != 0u) {
        const float4 motion = g_motion.Load(int3(pixel, 0));
        if (motion.z > 0.0f) {
            // The two pictures in the water; a pixel with no ray about it holds what the surface itself showed, and its cover.
            [branch] if (klass == kClassWater && raw.a > 0.0f) {
                Place under = (Place)0, over = (Place)0;
                slides = water_places(pixel, guide, motion, size, skipped, under, over);
                held_add(was_held, under, size, guide);
                held_add(was_held, over, size, guide);
            }
            [branch] if (klass != kClassWater && klass != kClassWaterFoam) {
                slides = glass_slides(pixel, guide, motion);
            }
            [branch] if (was_held.weight < 0.01f) {
                // Its surface there: the same item at the distance it had (2 % and a unit), facing within kFacetAgree of what it faced then.
                Place stood = (Place)0;
                stood.at = float2(id.xy) + 0.5f + motion.xy;
                stood.share = 1.0f;
                stood.away = motion.z;
                stood.taken = rt_footprint(g_guide_before, int2(floor(stood.at - 0.5f)), size, guide, motion.z, rt_normal_before(normal),
                                           rt_surface_moves(pixel, guide.r, motion), kFacetAgree, stood.normal);
                was_held = (Held)0;
                held_add(was_held, stood, size, guide);
            }
        }
    }
    const float3 sum = was_held.light;
    const float weight = was_held.weight, sum_cover = was_held.cover, frames = was_held.frames;  // sum_cover: the history's cover over the same taps
    const bool known = weight >= 0.01f;
    // The pixel's own ray, first held to what a ray brings there (a filled pixel is its neighbours' mean already).
    float3 here = raw.rgb;
    if (!skipped && (taps >= 3.0f || known)) {
        const float was = known ? rt_luma(sum / weight) : 0.0f;
        here *= min(1.0f, rt_outlier(ray_light(lum_first, lum_square, was > 1e-6f ? was : 0.0f)) / max(rt_luma(here), 1e-6f));
    }
    if (!skipped || taps == 0.0f) {
        first += here;
        square += here * here;
        taps += 1.0f;
    }
    const float3 mean = first / taps;
    // The room beside the spread is a hundredth of white in the light, and on glass a fortieth of the light itself in the dark: a hundredth there is
    // all a dark mirror floor shows, and a running body's old image stayed in it. Water keeps its own (its waves' light moves by more).
    const float3 least = klass == kClassWater || klass == kClassWaterFoam ? float3(0.01f, 0.01f, 0.01f) : min(0.025f * mean + 1e-4f, 0.01f);
    const float3 room = 1.25f * sqrt(max(square / taps - mean * mean, 0.0f)) + least;
    // A pixel with no cover this frame holds the history's only where the history covers it there (sum_cover > 0): an
    // uncovered history holds nothing, and the pixel falls to the case of none (counted where it is a hole).
    if (!known || (raw.a <= 0.0f && !(sum_cover > 0.0f))) {
        // A pixel left out whose cover no traced pixel of its surface gave, with no history either, is a hole: the clear
        // layer named it, the opaque layer left it to this one, and the unshaded pixel under it shows (counter 62, the
        // frame line's `uncovered`; `--finite` of tools/rt_aaa_invariants.py refuses any: RTAAA-042). The lone ones
        // are traced, so none is left; a cover of 0 its own surface's traced pixels give is the ground's in front.
        rt_count_sum(62u, skipped && !own ? 1u : 0u);
        put(id, guide, lerp(mean, here, 0.25f), 1.0f, raw.a);  // new: its face's mean for most of it
        return;
    }
    if (raw.a <= 0.0f) {
        // Left out, with no traced neighbour on its surface: the history alone, under the cover it had there (the
        // history's a is this layer's cover the frame before), over the same taps of its surface as its colour. By the
        // one pixel nearest the reprojected place a one-pixel sliver of a surface took its neighbour's cover, another
        // surface's or the ground's 0, and showed the unshaded pixel the opaque layer left it (RTAAA-042).
        put(id, guide, sum / weight, frames / weight, sum_cover / weight);
        return;
    }
    // The history's age by how much of the reprojected footprint is the same surface: half or more keeps it whole
    // (rt_sun_time.hlsl's rule), a sliver beside a disocclusion little.
    const float count = min(rt_revalidated(frames / weight) * saturate(weight * 2.0f) + 1.0f, rt_clear_frames(slides, rt_history_scale()));
    put(id, guide, lerp(clamp(sum / weight, max(mean - room, 0.0f), mean + room), here, 1.0f / count), count, raw.a);
}
