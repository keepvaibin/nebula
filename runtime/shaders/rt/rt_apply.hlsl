// SPDX-License-Identifier: GPL-3.0-only
// The traced picture, as two images the renderer puts over the scene's opaque layer: it multiplies the scene's colour
// by Factor, then adds Added (out = scene x Factor + Added). Where the tracer knows a surface's own colour (S.base, a
// 1), the scene's colour goes (Factor 0) and Added is the traced shading: the colour under full light, linear, by the
// light the surface takes, the sun's (its traced visibility V, its facing), the sky's and the bounce's (I, where the
// sky and bounce light ran; else the open sky by the near field's openness O), the lamps' (D), in the raster's own light
// (rt_tone.hlsli: no exposure; a dark stage as dark as the game made it), so a ground under a low sun is darker than a
// face square to it, as it is lit, and a shadow is the sky's share alone, the colour the sky and the bounce give it.
// Then the display's range: a shoulder on the brightest channel that keeps the hue, so a lit highlight bends to white
// and never clips; in the wide scene (HDR output) the light past white goes as it is. The console's light, clamped at white, goes with the scene's colour. Where only
// the record's colour is known (S.base a 0: no triangle found, a mesh past the bound arenas) that colour is shaded the
// same way: no pixel of the opaque layer takes the scene's colour by a factor. A glowing surface, the sky and a pixel
// with no surface keep the scene's.
// Under the player, the landing cue: the game's drop shadow under him (drawn by the raster no more) as a soft disc of
// shade along his drop, so where he will land shows as it does in the game.
// The surface's specular picture (rt_reflect_out.hlsl: the reflections, or I's light over the specular albedo, the
// lamps' highlights, the sun's highlight) adds over the diffuse, which takes the diffuse share its alpha holds.
// The lamps' light D in light units goes to LampsSeen, which the next frame's gather and reflections read at the hits
// the screen shows (rt_screen_lights).
// Where water, glass or ice of the clear layer stands in front of the opaque surface, its colour (rt_clear.hlsl, in the
// display's range already) goes in place of the scene's; the raster leaves those draws out. The lamps' light the next
// frame's hits read stays the opaque surface's.
// About a black hole's core (g_lens) the rays bend (rt_lens): the sky, the stars and what stands behind it are seen
// warped about its black horizon, and the faces near it take its disc's warm and violet light.
// Between the eye and what it sees, the air (a stage with air: rt_scatter.hlsl): the light it scatters toward the eye
// added, what it lets through of the surface's (Beer-Lambert): distance haze, a desert's golden air, shafts of sun
// between trees. Not over the sky: the game's sky is a picture with its own air painted in (the volume's reach of air
// over it lifted Freezeflame's black aurora sky from 1 to 24 of 255, turned Ghostly's navy grey-white and paled
// Dusty Dune's blue).
// Pass constants: g_pass.w bit 0 the near field is bound (t13), bit 1 the lamps' D (t14), bit 2 I (t16), bit 3 the
// specular picture (t17), bit 4 the air's scatter (t18), bit 5 the sun's V (t11; its part off: none).
#include "rt_common.hlsli"
#include "rt_shade.hlsli"
#include "rt_tone.hlsli"
#include "rt_air.hlsli"

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_sun_v : register(t11);     // rgb V filtered (rt_sun_blur's last step)
Texture2D<float4> g_material : register(t12);
Texture2D<float2> g_near : register(t13);      // x V_near over time (rt_near_time.hlsl); bound where g_pass.w bit 0
Texture2D<float4> g_lamps : register(t14);     // rgb D, the lamps' light filtered (rt_lights_space.hlsl's last step); bit 1
Texture2D<float4> g_base : register(t15);      // S.base: rgb the surface's colour under full light; bit 1
Texture2D<float4> g_indirect : register(t16);  // rgb I, the sky and bounce light (rt_indirect_up.hlsl); bit 2
Texture2D<float4> g_mirror : register(t17);    // rgb the specular picture in light units, a the diffuse share; bit 3
Texture3D<float4> g_scatter : register(t18);   // the air in front, integrated (rt_scatter.hlsl, rt_air_seen); bit 4
RT_FORMAT(rgba16f) RWTexture2D<float4> g_factor : register(u0);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_added : register(u1);  // rgb what is added over the scene's colour
RT_FORMAT(rgba16f) RWTexture2D<float4> g_lamps_seen : register(u2);  // rgb D in light units (the next frame's hits)

// How much of the light the landing cue takes at its middle.
static const float kLandingCue = 0.30f;
// The sun a leaf's far side takes: a crown of leaves this share of its own (the cook's 0.6: some 0.36), a card or a
// petal drawn from both sides this much (a green leaf passes a fifth to two fifths of the light).
static const float kCrownBack = 0.6f, kLeafBack = 0.3f;
// The share of a character's own raster light (rt_common.hlsli rt_eye_key) a face the sun does not reach is floored at:
// a trace of the game's key that follows the camera, so a character in deep shade still reads, never the key itself.
// At 0.85 (12-07, for Sea Slide's backlit penguins) the key, nearly white on a face toward the camera, lit Mario's
// shaded back and every backlit character as by a headlight: a flat cut-out over the ground the sun lights, where the
// owner's reference shows him shaded as the scene around him. At 0.2 a shade still reads as shade.
static const float kEyeKeyShare = 0.2f;
// The share of the near field's occlusion the art's fill floor (rt_common.hlsli rt_fill_floor) takes: the game's
// ambient reaches every face alike, and by the whole openness Bowser's Star Reactor's arena walls (a trench that sees
// a quarter of the sky) took 0.025 of light, near black, where the game shows them green; at half the contact shade
// in corners and under things still reads (game engines' ambient occlusion at a share).
static const float kFillOcclusion = 0.5f;
// The least share of a face square to the sun's light a face the sun does not reach takes, from the sky and the bounce
// together (the near field's occlusion by kFillOcclusion): the owner's reference 1 (Good Egg) shows a shade a third of
// its sunlit face. By the art's fill alone a space stage's shade was a tenth of its sun (0.106 against 0.849 on 22 of
// the 44 stages): the Skull Shark's lip rim and the pipe's inside black where the game shows them grey and green,
// Koopa Jr.'s hull and the Astro Dome's floor crushed. At 0.25 Koopa Jr.'s hull (its colour the game's, 84 45 0)
// still read 34 15 0 where the game shows 79 43 0. Not by a draw's own ambient past the frame's: a character's high
// ambient on top would light it as by a lamp.
static const float kShadeOfSun = 0.33f;
// The most light a surface takes from the sun, the sky, the bounce and the fill together, by its luminance: a surface
// the game shows fully lit shows its art (GX clamps its light at white, program.hlsli light_term's saturate). Summed past
// it the sun and a bright sky drove sunlit stone past white (the Dark Room's path 18 % white where the game shows 3 %).
// Held by its luminance, not a channel at a time, a warm sun keeps its hue: clamped per channel its red stopped at white
// while green and blue rose, and the sunlit ground went pale. The lamps, the mirror and the sun's highlight stay over it.
static const float kLightMost = 1.0f;

// A black hole's core (g_lens: centre in the eye's space, radius R, the horizon): a ray from the eye passing within
// kLensReach R of its centre is bent toward it as a point mass bends light: what is seen at b from the centre comes
// from b - R^2 / b (the point lens's map, its Einstein ring at the horizon: there the light from straight behind the
// hole, drawn round it), the pull eased by (1 - x^2)^3 (x: where b stands from R to kLensReach R) to exactly none at
// kLensReach R with no step in it or its first two slopes. The stars and the faces behind stretch round the horizon
// and close up at its edge, every side alike. By a fixed bend (0.3 rad at the horizon, far past the hole's own width
// on the screen) the ray crossed to the far side and showed the sky beside the tower: a blue crescent in the disc.
// The bent ray goes on from the hole's plane and shows what it meets (the reflections' walk,
// rt_mirror_seen: the stars and the nebula of the sky picture, the geometry behind the hole), over the game's own
// pixel by the same ease (`share`): whole at the horizon, none where the bend ends, so no edge shows where the lens
// stops and the scene's own light carries on. A ray passing inside R is swallowed: black, its edge eased over a tenth
// of R. The photon ring (the light circling the hole once before it leaves) a faint sheen on what is seen at 1.5R, no
// light of its own. At 1.4 rad over 5R, replacing the scene with its own warm rim, the lens read as a cartoon eye with a
// hard round seam. `far_`: how far the pixel's own surface is along the ray (0: none, the sky): a surface nearer than
// the hole's middle is not bent. False: no lens bends the ray.
static const uint kLensesMost = 4u;          // g_lens: rt_glue.cpp kRtLensesMost
static const float kLensReach = 3.0f;        // of R: where the game's warp ends (rt_glue.cpp kRtLensWarpReach)
static const float kLensRimSheen = 0.12f;    // the photon ring's lift of what is seen
static const float kLensRimWidth = 0.12f;    // of R
bool rt_lens(float3 dir, float far_, uint2 pixel, out float3 seen, out float share) {
    seen = float3(0.0f, 0.0f, 0.0f);
    share = 0.0f;
    [loop] for (uint n = 0u; n < kLensesMost; ++n) {
        const float4 lens = g_lens[n];
        if (!(lens.w > 0.0f)) {
            break;  // the nearest first; none past the first empty
        }
        const float t = dot(lens.xyz, dir);
        if (t <= 0.0f || (far_ > 0.0f && far_ < t)) {
            continue;
        }
        const float3 off = lens.xyz - t * dir;
        const float b = length(off);
        const float r = lens.w;
        if (b >= kLensReach * r) {
            continue;
        }
        rt_count_sum(39u, 1u);  // pixels a black hole bends or swallows
        share = 1.0f;
        if (b < r) {
            return true;  // past its horizon: no light comes back
        }
        const float x = saturate((b - r) / ((kLensReach - 1.0f) * r));
        const float ease = (1.0f - x * x) * (1.0f - x * x) * (1.0f - x * x);
        const float source_b = b - (r * r / b) * ease;  // at or past 0 for b at or past R
        const float3 source = lens.xyz - (off / b) * source_b;  // on the hole's plane, where the light seen comes from
        const float3 bent = normalize(source);
        uint seed = rt_seed(pixel, g_more.y, 71u);
        // From the hole's plane on (its core and dust are out of the tracer's scene): what stands behind it.
        const float3 behind = rt_mirror_seen(source, bent, abs(g_ray.x), kRtShadeSunRay | kRtShadeLightRay, seed);
        const float rim = (b - 1.5f * r) / (kLensRimWidth * r);
        seen = behind * (1.0f + kLensRimSheen * exp(-rim * rim)) * smoothstep(r, 1.1f * r, b);
        share = ease;
        return true;
    }
    return false;
}

// The light a black hole's disc gives the faces near it (the dust it pulls in, glowing as it falls): warm orange near the
// hole, violet farther out, falling as the square of the distance from it, nothing past 12R; at 2R a face square to it
// takes kAccretion / 4 of it. `place` and `normal` in the eye's space.
static const float kAccretion = 0.6f;
static const float3 kAccretionWarm = float3(1.0f, 0.48f, 0.16f), kAccretionViolet = float3(0.52f, 0.30f, 1.0f);
float3 rt_accretion(float3 place, float3 normal) {
    float3 light = float3(0.0f, 0.0f, 0.0f);
    [loop] for (uint n = 0u; n < kLensesMost; ++n) {
        const float4 lens = g_lens[n];
        if (!(lens.w > 0.0f)) {
            break;
        }
        const float3 to = lens.xyz - place;
        const float d = length(to);
        const float r = lens.w;
        if (d >= 12.0f * r || d <= r) {
            continue;
        }
        const float near_ = r / d;
        const float3 hue = lerp(kAccretionWarm, kAccretionViolet, smoothstep(2.0f * r, 10.0f * r, d));
        light += hue * (kAccretion * near_ * near_ * saturate(dot(normal, to / d)) * (1.0f - smoothstep(8.0f * r, 12.0f * r, d)));
    }
    return light;
}

// A black hole's lens over this pixel (rt_lens): its share and what it shows, in the display's units.
static float g_lens_share = 0.0f;
static float3 g_lens_seen = float3(0.0f, 0.0f, 0.0f);

// The pixel's factor and added colour, the lens's view over them by its share. The clear layer (rt_clear.hlsl) is drawn
// over them by the renderer where the game drew its first water or glass (RenderCore::rt_clear_over).
// A hot body's moving crust (lava, a sun: item word 1 kRtItemHot): molten rock cools to dark plates that the flow under
// them breaks and drifts apart, the melt glowing in the cracks between; the art's own glow scaled by it, about its own
// mean so the body lights its place as before. Cells kCrustCell units wide (3D, the world's: a fall of lava or a sun's
// ball as a pool), drifting at kCrustDrift units a second; a crack kCrackWidth of a cell wide; the plates at kCrustDim
// of the glow, the cracks kMeltHot, each plate breathing by kCrustBreath at its own pace. Faded to 1 where a cell is
// under kCrustPixels pixels across, so the far lava never shimmers.
static const float kCrustCell = 170.0f, kCrustDrift = 9.0f, kCrackWidth = 0.18f, kCrustDim = 0.62f, kMeltHot = 1.9f,
                   kCrustBreath = 0.12f, kCrustPixels = 6.0f;
float crust_hash(float3 c) {
    return frac(sin(dot(c, float3(127.1f, 311.7f, 74.7f))) * 43758.5453f);
}
float3 crust_point(float3 c) {
    return float3(crust_hash(c), crust_hash(c + 19.19f), crust_hash(c + 47.47f));
}
float lava_crust(float3 world, float footprint) {
    const float fade = saturate((kCrustCell / max(footprint, 1e-3f) - kCrustPixels) / kCrustPixels);
    if (fade <= 0.0f) {
        return 1.0f;
    }
    const float seconds = g_stage.z;
    const float3 q = world / kCrustCell + float3(0.37f, -0.21f, 0.29f) * (seconds * kCrustDrift / kCrustCell);
    const float3 cell = floor(q);
    float nearest = 8.0f, second = 8.0f;
    float3 nearest_cell = cell;
    [unroll] for (int z = -1; z <= 1; ++z) {
        [unroll] for (int y = -1; y <= 1; ++y) {
            [unroll] for (int x = -1; x <= 1; ++x) {
                const float3 c = cell + float3(x, y, z);
                const float3 d = c + crust_point(c) - q;
                const float d2 = dot(d, d);
                if (d2 < nearest) {
                    second = nearest;
                    nearest = d2;
                    nearest_cell = c;
                } else if (d2 < second) {
                    second = d2;
                }
            }
        }
    }
    // The way to the plate's edge (F2 - F1 of the distances): the melt where it is under kCrackWidth.
    const float edge = sqrt(second) - sqrt(nearest);
    const float melt = 1.0f - smoothstep(0.0f, kCrackWidth, edge);
    const float breath = 1.0f + kCrustBreath * sin(6.2831853f * (crust_hash(nearest_cell + 3.3f) + seconds * (0.05f + 0.1f * crust_hash(nearest_cell))));
    const float glow = lerp(kCrustDim * breath, kMeltHot, melt);
    return lerp(1.0f, glow, fade);
}

void apply_put(uint2 id, float4 factor, float4 added) {
    if (g_lens_share > 0.0f) {
        factor.rgb *= 1.0f - g_lens_share;
        added.rgb = lerp(added.rgb, g_lens_seen, g_lens_share);
    }
    g_factor[id] = rt_finite(factor);
    g_added[id] = rt_finite(added);
}

// The landing cue (g_more.z bit 13; its line in g_pass_value, core::RtFrameInput::cue): on a face looking up against the
// drop, from above the feet to the drop's end, a disc as wide as the body, its edge widening with the fall as the drop
// light's (g_stage.w) and its shade fading toward the end. 1: no cue there.
float landing_cue(int2 pixel, float3 normal) {
    const float3 place = place_at(pixel);
    const float4 feet = g_pass_value[0], way = g_pass_value[1];
    const float start = g_pass_value[2].x;
    const float3 off = place - feet.xyz;
    const float along = dot(off, way.xyz);
    if (place.z == 0.0f || along <= start || along > way.w || dot(normal, way.xyz) >= 0.0f) {
        return 1.0f;
    }
    const float height = along - start;
    const float aside = length(off - along * way.xyz);
    const float wide = max(height * g_stage.w, 1.0f);
    const float under = 1.0f - smoothstep(feet.w - wide, feet.w + wide, aside);
    const float fade = 1.0f - saturate(height / max(way.w - start, 1.0f));
    return lerp(1.0f, 1.0f - under * fade, kLandingCue);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_factor.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int3 pixel = int3(id.xy, 0);
    const float4 guide = g_guide.Load(pixel);
    // A developer's view (core::RtFrameInput::view): 1 what each pixel is shaded from, 2 its colour, 3 its light, 4 the
    // sun's, 5 the specular picture, 6 I as traced (before its limits), 7 I with no neighbour's reservoir
    // (rt_indirect.hlsl).
    const uint view = g_more.z >> 16u & 7u;
    // Through a black hole's lens: the bent ray's light over the scene's (the sky's too) by its share (apply_put); in
    // place of it where whole.
    if (view == 0u && g_lens[0].w > 0.0f) {
        const float3 place = guide.a == 0.0f ? float3(0.0f, 0.0f, 0.0f) : place_at(pixel.xy);
        const float far_ = length(place);
        const float3 dir = far_ > 0.0f ? place / far_ : normalize(rt_eye_ray(g_ray, float2(pixel.xy) + 0.5f));
        float3 seen;
        float share;
        if (rt_lens(dir, far_, id.xy, seen, share)) {
            g_lens_share = share;
            g_lens_seen = rt_tone(seen);
            if (share >= 1.0f) {
                apply_put(id.xy, float4(0.0f, 0.0f, 0.0f, 1.0f), float4(0.0f, 0.0f, 0.0f, 0.0f));
                g_lamps_seen[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
                return;
            }
        }
    }
    if (guide.a == 0.0f) {
        // The sky (the raster's) as the game draws it: its picture holds its own air.
        apply_put(id.xy, view == 1u ? float4(1.0f, 0.25f, 0.25f, 1.0f) : float4(1.0f, 1.0f, 1.0f, 1.0f), float4(0.0f, 0.0f, 0.0f, 0.0f));
        g_lamps_seen[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    // The census of items (--diagnostics rt-items; rt_glue.cpp rt_print_items): the pixel's item, its pixels and the
    // sums of their place over 8, three words an item in the occluder bins.
    if ((g_more.z & kRtCountItems) != 0u) {
        const uint census_item = g_item_map.Load(pixel).x;
        if (census_item < kRtItemCensusRows) {  // row 0: a traced pixel the item map names no item
            const uint at = kOccluderFirst + census_item * 3u;
            InterlockedAdd(g_counters[at], 1u);
            InterlockedAdd(g_counters[at + 1u], id.x >> 3u);
            InterlockedAdd(g_counters[at + 2u], id.y >> 3u);
        }
    }
    const float3 smooth_ = rt_unoct(g_normals.Load(pixel).rg);
    const uint flags = uint(g_material.Load(pixel).b * 255.0f + 0.5f);
    if ((flags & kSurfaceEmissive) != 0u) {
        // It shows itself; a hot body by its moving crust (lava_crust).
        const uint hot_item = g_item_map.Load(pixel).x;
        float hot = 1.0f;
        if (hot_item != 0u && (g_items.Load(g_at.x + (hot_item - 1u) * kItemBytes + 4u) & kRtItemHot) != 0u) {
            const float3 hot_at = place_at(pixel.xy);
            hot = lava_crust(rt_wave_world(hot_at), length(hot_at) * abs(g_ray.x));
        }
        // Under water the glow comes to the eye through the water as every surface does (rt_eye_medium): its colour,
        // the game's picture, first freed of the game's fog its draw laid (rt_unfog: the medium is the one fog under
        // water), then by what the water lets through and its light added. Its picture went to the eye whole while
        // everything about it took the water twice.
        if (rt_eye_under()) {
            const float3 glow_at = place_at(pixel.xy);
            const bool air_traced = (g_pass.w & 16u) != 0u;
            const float4 air = air_traced ? rt_air_seen(g_scatter, g_wrap, float2(pixel.xy) + 0.5f, -glow_at.z) : float4(0.0f, 0.0f, 0.0f, 1.0f);
            const float3 through = rt_enc(rt_water_view(length(glow_at)));
            const float3 medium = rt_tone(rt_eye_medium(float3(0.0f, 0.0f, 0.0f), air, air_traced, length(glow_at)));
            float4 fog = float4(0.0f, 0.0f, 0.0f, 0.0f);
            if (hot_item != 0u) {
                fog = rt_fog_of(g_at.x + (hot_item - 1u) * kItemBytes, -glow_at.z);
            }
            const float3 factor = hot * through / max(1.0f - fog.a, 0.05f);
            apply_put(id.xy, float4(factor, 1.0f), float4(medium - fog.rgb * fog.a * factor, 0.0f));
        } else {
            apply_put(id.xy, float4(hot, hot, hot, 1.0f), float4(0.0f, 0.0f, 0.0f, 0.0f));
        }
        g_lamps_seen[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    const float turned = dot(smooth_, g_sun.xyz);
    // A face turned from the sun takes none of it, but for a leaf: a sheet drawn from both sides (a leaf card, a petal)
    // or a crown of leaves (its item's far-side share, word 14 bits 26-31) passes part of the sun through to the side
    // the eye sees (rt_sun.hlsl traces V from that side), tinted by the leaf it passes: a backlit bush is a darker,
    // deeper green than its sunlit face, never brighter.
    const uint own_item = g_item_map.Load(pixel).x;
    const float crown = own_item != 0u ? float(g_items.Load(g_at.x + (own_item - 1u) * kItemBytes + 56u) >> 26u) / 63.0f : 0.0f;
    const float back_share = crown > 0.0f ? crown * kCrownBack : ((flags & kSurfaceTwoSided) != 0u ? kLeafBack : 0.0f);
    const float facing = turned >= 0.0f ? saturate(turned) : saturate(-turned) * back_share;
    const bool sun_traced = (g_more.z & 1u) != 0u;
    // The sky's light by how open the surface is to it near by (O: a foot's contact, a corner; 1 in the reference).
    const float open_ = (g_pass.w & 1u) != 0u ? saturate(g_near.Load(pixel).x) : 1.0f;
    // The sun's V as traced (g_pass.w bit 5); with its part off, unshadowed but for the near field's contact shade.
    const float3 v = !sun_traced ? float3(0.0f, 0.0f, 0.0f) : (g_pass.w & 32u) != 0u ? saturate(g_sun_v.Load(pixel).rgb) : open_.xxx;
    const float3 sky = max(g_sky_light.rgb, 0.0f);
    // The sky's and the bounce's light as the surface takes it: I where the sky and bounce light ran (it holds the near
    // field's openness where that ran with it), held to its limits against the open sky; else the open sky by O.
    float3 sky_seen = sky * open_;
    if ((g_pass.w & 4u) != 0u) {
        sky_seen = rt_indirect_held(g_indirect.Load(pixel).rgb);
    }
    // Its own light against the frame's (rt_item_light): the raster's ambient and key for its draw.
    RtItemLight own = rt_item_light_frame();
    const bool character_ = own_item != 0u && rt_item_character(g_at.x + (own_item - 1u) * kItemBytes);
    if (own_item != 0u) {
        own = rt_item_light(g_at.x + (own_item - 1u) * kItemBytes);
    }
    // A character's own ambient no brighter than the frame's: the game's high ambient on a character (Sea Slide's
    // penguins 3.7 to 9.1 times the frame's, Mario's own) is its rig's, which lifts it to white wherever the camera
    // stands; over the traced sky it lit Toy Time's Mario whole in the shade where the Gearmo beside him lay dark.
    if (character_) {
        own.sky = min(own.sky, 1.0f);
    }
    sky_seen = rt_item_sky(own, sky_seen, sky, open_);
    sky_seen = max(sky_seen, rt_fill_floor(own, sky) * lerp(1.0f, open_, kFillOcclusion));
    if (sun_traced) {
        const float sky_luma = dot(sky, kLuminance);
        const float square = dot(rt_own_sun(own, rt_sun_facing(1.0f) * own.sun), kLuminance);
        if (sky_luma > 1e-6f) {
            sky_seen = max(sky_seen, rt_frame_ambient(sky) * (min(own.sky, 1.0f) * (kShadeOfSun * square / sky_luma)) *
                                         lerp(1.0f, open_, kFillOcclusion));
        }
    }
    // A character's shade in the frame's ambient colour at its own strength: the game lights a character by its own
    // light set, never in the sky picture's colour. In the blue sky's hue Sea Slide's penguins' white bellies read
    // lavender (144 158 202 where the game shows 255 255 255) once the eye key fell to a trace.
    if (character_) {
        sky_seen = rt_frame_ambient(sky_seen);
    }
    // The fill the raster lights it by besides the key (a planet's second light). Not a character's: its fill is its
    // rig's light by the camera (light 1), unshadowed, and on Toy Time's Mario it lit his back whole in the shade.
    if (own_item != 0u && !character_) {
        sky_seen += rt_fill_light(g_at.x + (own_item - 1u) * kItemBytes, smooth_, place_at(pixel.xy), own) * open_;
    }
    // The light it takes, in the light units the lamps and the specular picture are kept in (the display's).
    const float4 base = g_base.Load(pixel);
    const float3 lamps = (g_pass.w & 2u) != 0u ? max(g_lamps.Load(pixel).rgb, 0.0f) : float3(0.0f, 0.0f, 0.0f);
    float cue = 1.0f;
    if ((g_more.z & 8192u) != 0u) {
        cue = landing_cue(pixel.xy, smooth_);
        rt_count_sum(33u, cue < 1.0f ? 1u : 0u);  // pixels under the landing cue
    }
    const float3 colour = rt_lin(base.rgb);
    // The sun through a leaf takes the leaf's hue on the way (half of it), no channel past the light that met it: by
    // its colour over its luminance (up to 3x) a red or a deep green leaf shone brighter backlit than sunlit.
    float3 sun_tint = float3(1.0f, 1.0f, 1.0f);
    if (turned < 0.0f && back_share > 0.0f) {
        const float most = max(colour.r, max(colour.g, colour.b));
        sun_tint = most > 1e-4f ? lerp(sun_tint, colour / most, 0.5f) : sun_tint;
    }
    const float3 sun = rt_own_sun(own, (sun_traced ? rt_sun_facing(facing) : float3(0.0f, 0.0f, 0.0f)) * own.sun);  // by n.l, the raster's curve
    float3 light = sun * sun_tint * v + sky_seen;
    // A character's own raster light (rt_eye_key) floors its light where the sun does not reach it: by the share of a
    // face square to the sun that this one takes, none where it is sunlit.
    float reach = 1.0f;
    if (own_item != 0u) {
        const float most = dot(rt_sun_facing(1.0f) * own.sun, kLuminance);
        reach = sun_traced && most > 1e-4f ? saturate(dot(sun * v, kLuminance) / most) : 0.0f;
        const float3 game = rt_own_sun(own, rt_eye_key(g_at.x + (own_item - 1u) * kItemBytes, smooth_, place_at(pixel.xy), own)) * (kEyeKeyShare * open_);
        light = lerp(light, max(light, game), 1.0f - reach);
    }
    light *= min(kLightMost / max(dot(light, kLuminance), 1e-6f), 1.0f);
    if (g_lens[0].w > 0.0f) {
        light += rt_accretion(place_at(pixel.xy), smooth_);
    }
    // The lamps' light, for the next frame's hits the screen shows.
    g_lamps_seen[id.xy] = rt_finite(float4(lamps, 0.0f));
    const float4 mirror = (g_pass.w & 8u) != 0u ? g_mirror.Load(pixel) : float4(0.0f, 0.0f, 0.0f, 1.0f);
    if (view != 0u) {
        const float3 shown = view == 1u ? (base.a > 0.5f ? float3(0.2f, 0.9f, 0.2f) : float3(0.2f, 0.3f, 1.0f)) * (0.4f + 0.6f * facing)
                           : view == 2u ? colour
                           : view == 3u ? (light + lamps) * 0.5f  // the sun's, the sky's and the lamps'
                           : view == 5u ? max(mirror.rgb, 0.0f)
                           : view >= 6u ? ((g_pass.w & 4u) != 0u ? max(g_indirect.Load(pixel).rgb, 0.0f) : sky) * 0.5f
                           : sun * v * 0.5f;
        if (view == 1u) {
            apply_put(id.xy, float4(0.0f, 0.0f, 0.0f, 1.0f), float4(rt_display(shown), 0.0f));  // the clear layer's walk shown
        } else {
            g_factor[id.xy] = float4(0.0f, 0.0f, 0.0f, 1.0f);
            g_added[id.xy] = rt_finite(float4(rt_display(shown), 0.0f));
        }
        return;
    }
    // The traced shading in place of the scene's: the diffuse by its share, the specular picture over it. A character's
    // colour its program passes white by (S.base's alpha, rt_base_over: a lit channel doubled) takes its light that
    // many times again, each channel clamped at white as the game's stage clamps it: a Sea Slide penguin's belly white
    // at half light (it read grey, its white by the traced light alone). A character's light is the game's own light
    // set's (rt_eye_key), in the game's units; the world's traced light is held to its look under full light (1 its
    // art as drawn), where the factor again lit Good Egg's sunlit boards orange (e53). The factor on the display's
    // values, in linear light.
    const bool character = own_item != 0u && (g_items.Load(g_at.x + (own_item - 1u) * kItemBytes + 4u) & kItemSetCharacter) != 0u;
    // By the sun's reach: the factor is the game's lit channel doubled under its key, never in the shade (by the
    // whole factor, 2^2.2 in linear light, Mario's cap and overalls shone out of a shadow).
    const float over = character ? lerp(1.0f, rt_base_over(base.a), reach) : 1.0f;
    float3 lit = colour * (light * cue + lamps);
    if (over > 1.0f) {
        lit = min(lit * rt_lin(over.xxx).x, 1.0f);
    }
    float3 shaded = lit * saturate(mirror.a) + max(mirror.rgb, 0.0f) * cue;
    {
        const bool air_traced = (g_pass.w & 16u) != 0u;
        const float3 seen_at = place_at(pixel.xy);
        const float4 air = air_traced ? rt_air_seen(g_scatter, g_wrap, float2(pixel.xy) + 0.5f, -seen_at.z) : float4(0.0f, 0.0f, 0.0f, 1.0f);
        shaded = rt_eye_medium(shaded, air, air_traced, length(seen_at));
    }
    rt_count_sum(32u, dot(light, kLuminance) < 0.98f ? 1u : 0u);  // pixels the traced light darkens
    rt_count_sum(34u, base.a > 0.5f ? 0u : 1u);                             // pixels shaded on the record's colour
    // The game's fog over the draw's colour, as its program lays it (rt_fogged): the traced colour in its place. Not
    // under water: there the traced medium (rt_eye_medium) is the fog, and the game's teal fog over it fogged every
    // surface twice into a flat murk.
    float3 shown = rt_tone(shaded);
    if (own_item != 0u && !rt_eye_under()) {
        shown = rt_fogged(g_at.x + (own_item - 1u) * kItemBytes, shown, -place_at(pixel.xy).z);
    }
    // pixels whose light or colour is not finite (a NaN or an infinity; apply_put's rt_finite shows them black)
    rt_count_sum(52u, rt_is_finite(light) && rt_is_finite(shown) ? 0u : 1u);
    apply_put(id.xy, float4(0.0f, 0.0f, 0.0f, 1.0f), float4(shown, 0.0f));
}
