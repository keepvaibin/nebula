// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The traced picture, as two images the renderer puts over the scene's opaque layer: it multiplies the scene's colour
// by Factor, then adds Added (out = scene x Factor + Added). Where the tracer knows a surface's own colour (S.base, a
// 1), the scene's colour goes (Factor 0) and Added is the traced shading: the colour under full light, linear, by the
// light the surface takes, the sun's (its traced visibility V, its facing) and in one the lamps', the sky's and the bounce's
// (DiffuseOut = D + I; the open sky where neither ran), in the raster's own light
// (rt_tone.hlsli: no exposure; a dark stage as dark as the game made it), so a ground under a low sun is darker than a
// face square to it, as it is lit, and a shadow is the sky's share alone, the colour the sky and the bounce give it.
// Then the display's range: a shoulder on the brightest channel that keeps the hue, so a lit highlight bends to white
// and never clips; in the wide scene (HDR output) the light past white goes as it is. The console's light, clamped at white, goes with the scene's colour. Where only
// the record's colour is known (S.base a 0: no triangle found, a mesh past the bound arenas) that colour is shaded the
// same way: no pixel of the opaque layer takes the scene's colour by a factor. A glowing surface, the sky and a pixel
// with no surface keep the scene's.
// With the eye under water, the lines the waves overhead draw of the sun (sun_lines) are laid on here, over the filtered shadow.
// Under the player, the landing cue (the menu's PLATFORMING LANDING SHADOW): airborne by default, a gentle soft disc
// along his drop only while he is in the air, so where he will land shows; none while he stands on the ground, where
// his boots' traced shadow is his only one. Where the traced sun does not reach the ground under him (below it, or no
// sun at all) he keeps a soft shadow straight under him, standing or in the air, whatever the menu's cue. Every other
// shadow is the traced sun's and the lamps' alone.
// The surface's specular picture (rt_specular.hlsli: the reflections, the lamps' highlights, the sun's highlight) adds over the diffuse, in the same pass: both ask
// the same surface, and a picture of it handed over between two passes was eight bytes a pixel written and read.
// Where water, glass or ice of the clear layer stands in front of the opaque surface, its colour (rt_clear.hlsl, in the
// display's range already) goes in place of the scene's; the raster leaves those draws out.
// About a black hole's core (g_lens) the rays bend (rt_lens): the sky, the stars and what stands behind it are seen
// warped about its black horizon, and the faces near it take its disc's warm and violet light.
// Between the eye and what it sees, the air (a stage with air: rt_scatter.hlsl): the light it scatters toward the eye
// added, what it lets through of the surface's (Beer-Lambert): distance haze, a desert's golden air, shafts of sun
// between trees. Not over the sky: the game's sky is a picture with its own air painted in (the volume's reach of air
// over it lifted Freezeflame's black aurora sky from 1 to 24 of 255, turned Ghostly's navy grey-white and paled
// Dusty Dune's blue).
// Factor and Added are one word a pixel each (rt_denoise_packed.hlsli denoise_packed), which the renderer's draws unpack (utility shader TracedPs).
// Pass constants: g_pass.w bit 0 the lamps' light as traced (t13), bit 1 the denoiser's two (t14, t17: the raw four are not read), bit 2 I
// as traced (t16), bit 3 the specular picture is made (not in the reference's sun alone), bit 4 the air's scatter (t18), bit 5 the sun's V (t11; its part off:
// none), bit 6 the lamps' highlights as traced (t19), bit 7 R as traced (t20). The radiance cache is read for a thin sheet's far side (rt_sharc.hlsli
// rt_sharc_find_smooth). It draws no blue noise, whose place t20 is.
// Two builds: NEBULA_RT_LENS 1 (rt_apply_lens.hlsl) on a frame with a black hole in view, 0 on every other, with no bent ray in it.
#ifndef NEBULA_RT_LENS
#define NEBULA_RT_LENS 0
#endif
#define NEBULA_RT_SHARC 1
#include "rt_common.hlsli"
#include "rt_shade.hlsli"
#include "rt_tone.hlsli"
#include "rt_air.hlsli"
#include "rt_fur.hlsli"
#include "rt_mirror.hlsli"  // mirror_surface: what the pixel is made of
#include "rt_specular.hlsli"
#include "../pbr/exact_hit.hlsli"
#include "rt_denoise_common.hlsli"  // denoise_raw

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_sun_v : register(t11);     // rgb V filtered (rt_sun_blur's last step)
Texture2D<float4> g_material : register(t12);
Texture2D<float4> g_lamps : register(t13);     // rgb D as traced (rt_lights.hlsl); bit 0
Texture2D<uint> g_diffuse : register(t14);     // DiffuseOut: D + I, the light on the body from all but the sun; bit 1
Texture2D<float4> g_base : register(t15);      // S.base: rgb the surface's colour under full light; bit 1
Texture2D<float4> g_indirect : register(t16);  // rgb I as traced, the sky and bounce light (rt_indirect.hlsl); bit 2
Texture2D<uint> g_specular : register(t17);    // SpecularOut: R (I where no lobe is traced) and the lamps' highlights over what the surface mirrors; bit 1
Texture3D<float4> g_scatter : register(t18);   // the air in front, integrated (rt_scatter.hlsl, rt_air_seen); bit 4
Texture2D<float4> g_lights_spec : register(t19);  // the lamps' highlights as traced (rt_lights.hlsl), over what the surface mirrors; bit 6
Texture2D<float4> g_reflect : register(t20);   // R as traced (rt_reflect.hlsl); bit 7
// Matter Splatter's blurred edge picture (FallOutFieldDraw's mEdgeBlurred, a quarter of the frame), where g_clip.z has
// kClipEdge.
Texture2D<float4> g_edge_picture : register(t8);
RT_FORMAT(r32ui) RWTexture2D<uint> g_factor : register(u0);
RT_FORMAT(r32ui) RWTexture2D<uint> g_added : register(u1);  // what is added over the scene's colour

// The landing cue's modes (g_pass_value[2].y: RenderConfig::ray_tracing_landing_shadow): off, airborne, classic.
static const uint kCueOff = 0u, kCueAirborne = 1u, kCueClassic = 2u;
// How much of the light the cue takes at its middle: airborne, a gentle mark of where he will land; classic, the
// game's disc as it reads on lit grass (L-DROP).
static const float kLandingCueAirborne = 0.30f, kLandingCueClassic = 0.65f;
// Airborne: his clearance over the ground below him (along his gravity) at which the cue starts and is whole. Under
// kCueGrounded he stands on it (a step, a slope, a jump's first frames) and his boots' traced shadow is his only one.
static const float kCueGrounded = 25.0f, kCueWhole = 80.0f;
// The player's own shadow where no sun reaches his ground (g_pass_value[2].z at its middle: core::rt_player_shadow):
// its radius in his body's across, and by how much it widens a unit of his height; its height at half strength; from
// how far above his feet down it lies (the ground under one boot, not the boots).
static const float kShadeWide = 1.2f, kShadeSpread = 0.3f, kShadeHalf = 250.0f, kShadeAbove = 16.0f;
// In a shade that is not his own (a wall's, a roof's) he has it too (g_pass_value[2].w at its middle): what keeps the sun off is asked
// for from this far along the sun's way, past his own body.
static const float kShadePast = 250.0f;
// The share of the water's own hue a glow seen under water takes (the rest its luminance alone): its light comes from
// the body itself, far stronger than what the water scatters into the way, so it keeps its hue as a lamp in fog does.
static const float kUnderGlowHue = 0.25f;
// What a switched-off part shows with no light on it (row 298), in linear light: a matte grey, this much and this share of
// the root of its art's brightness (dark art stays legible), about as dark as the game draws its own locked walkways.
static const float kItemOffSeen = 0.003f, kItemOffSeenArt = 0.024f;

// A black hole's core (g_lens: centre in the eye's space, radius R, the horizon): a ray from the eye passing within
// kLensReach R of its centre is bent toward it as a point mass bends light: what is seen at b from the centre comes
// from b - R^2 / b (the point lens's map, its Einstein ring at the horizon: there the light from straight behind the
// hole, drawn round it), the pull eased by (1 - x^2)^3 (x: where b stands from R to kLensReach R) to exactly none at
// kLensReach R with no step in it or its first two slopes. The stars and the faces behind stretch round the horizon
// and close up at its edge, every side alike. By a fixed bend (0.3 rad at the horizon, far past the hole's own width
// on the screen) the ray crossed to the far side and showed the sky beside the tower: a blue crescent in the disc.
// The bent ray goes on from where it crosses the hole's plane and shows what it meets (the reflections' walk,
// rt_mirror_seen: the stars and the nebula of the sky picture, the geometry behind the hole). It stands whole in place of the
// pixel's own picture where the two are apart on the screen, and eases into it (`share`) where the bend is as good as none, so
// no edge shows where the lens stops and the scene's own light carries on. What stands close behind the hole (kLensNear R) is hardly
// moved by it and is not bent at all: neither its own pixels nor a bent ray's, which starts past it. Bent, the end of Bowser's slide
// beside the hole lay where the game's own depth holds the sky, and the hole's dust was drawn over it: half see-through (row 341).
// A ray passing inside R is swallowed: black,
// its edge eased over a tenth of R. The photon ring (the light circling the hole once before it leaves) a faint sheen on what is seen at 1.5R, no
// light of its own. At 1.4 rad over 5R, replacing the scene with its own warm rim, the lens read as a cartoon eye with a
// hard round seam. `far_`: how far the pixel's own surface is along the ray (0: none, the sky): a surface nearer than
// the hole's middle is not bent. False: no lens bends the ray.
#if NEBULA_RT_LENS
static const uint kLensesMost = 4u;          // g_lens: rt_glue.cpp kRtLensesMost
static const float kLensReach = 3.0f;        // of R: where the game's warp ends (rt_glue.cpp kRtLensWarpReach)
static const float kLensTurn = 0.0025f;     // radians on the screen: four pixels of a picture 1440 high
static const float kLensNear = 12.0f;       // of R behind the hole's plane: a solid nearer than this keeps its place (rt_accretion's reach)
static const float kLensRimSheen = 0.12f;    // the photon ring's lift of what is seen
static const float kLensRimWidth = 0.12f;    // of R
static const uint kLensDraws = 2u;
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
        if (far_ > 0.0f && far_ - t < kLensNear * r) {
            continue;  // a solid by the hole stands where it is; the hole's drawn core covers what it covers
        }
        share = 1.0f;
        if (b < r) {
            rt_count_sum(39u, 1u);  // pixels a black hole bends or swallows
            return true;  // past its horizon: no light comes back
        }
        const float x = saturate((b - r) / ((kLensReach - 1.0f) * r));
        const float ease = (1.0f - x * x) * (1.0f - x * x) * (1.0f - x * x);
        const float source_b = b - (r * r / b) * ease;  // at or past 0 for b at or past R: what is far off is seen from there
        // How much wider the bent ray's cone is than the pixel's own (source_b's slope over b): the lens draws the far picture
        // together there, and read with the pixel's own cone the clouds' edges came out as saw teeth.
        const float squeeze = 1.0f + (r * r / (b * b)) * ease + (r / b) * 6.0f * x * (1.0f - x * x) * (1.0f - x * x) / (kLensReach - 1.0f);
        // The ray crosses the hole's plane where it was going, turns there, and is asked from kLensNear R on.
        const float3 bent = normalize(lens.xyz - (off / b) * source_b);
        const float3 crossing = t * dir + bent * (kLensNear * r);
        // The bent picture stands whole wherever the bend moves this pixel's picture by more than kLensTurn on the screen, and
        // eases into the pixel's own only within it: two pictures laid over each other further apart than that show
        // everything twice, half see-through.
        share = smoothstep(0.0f, kLensTurn, length(bent - dir) * (far_ > 0.0f ? saturate((far_ - t) / far_) : 1.0f));
        if (!(share > 0.0f)) {
            continue;
        }
        rt_count_sum(39u, 1u);
        // What stands far behind it (its core and dust are out of the tracer's scene). No filter comes after,
        // so its sun's point and lamps are two fixed draws, the same at every pixel and frame: drawn anew each time, the
        // whole bent picture boiled. Two, so that a soft shadow has a step between.
        float3 behind = float3(0.0f, 0.0f, 0.0f);
        [loop] for (uint k = 0u; k < kLensDraws; ++k) {
            uint seed = rt_seed(uint2(0u, 0u), k, 71u);
            g_look_eye = true;  // the eye's own view, bent: the drawn sky
            behind += rt_mirror_seen(crossing, bent, abs(g_ray.x) * squeeze, kRtShadeSunRay | kRtShadeLightRay, seed) / float(kLensDraws);
            g_look_eye = false;
        }
        const float rim = (b - 1.5f * r) / (kLensRimWidth * r);
        seen = behind * (1.0f + kLensRimSheen * exp(-rim * rim)) * smoothstep(r, 1.1f * r, b);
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
#endif

// The pixel's factor and added colour, the lens's view over them by its share. The clear layer (rt_clear.hlsl) is drawn
// over them by the renderer where the game drew its first water or glass (RenderCore::rt_clear_over).
// A hot body's slow flow (lava, a sun: item word 1 kRtItemHot): the art's own glow swelling and ebbing about its mean
// by kFlowSwing in soft blobs kFlowCell units wide (3D value noise, the world's: a fall of lava or a sun's ball as a
// pool, two octaves), drifting at kFlowDrift units a second; the body lights its place as before. No edges of its own:
// the plates and cracks it had (Voronoi cells) laid straight-edged dark polygons over Lava00_v's painted melt on
// Bouldergeist's planet, edges the art does not have (the owner, 12-09). Faded to 1 where a blob is under kFlowPixels
// pixels across, so the far lava never shimmers.
static const float kFlowCell = 170.0f, kFlowDrift = 9.0f, kFlowSwing = 0.14f, kFlowPixels = 6.0f;
float crust_hash(float3 c) {
    return frac(sin(dot(c, float3(127.1f, 311.7f, 74.7f))) * 43758.5453f);
}
float flow_noise(float3 q) {
    const float3 c = floor(q), f = q - c, u = f * f * (3.0f - 2.0f * f);
    const float x00 = lerp(crust_hash(c), crust_hash(c + float3(1.0f, 0.0f, 0.0f)), u.x);
    const float x10 = lerp(crust_hash(c + float3(0.0f, 1.0f, 0.0f)), crust_hash(c + float3(1.0f, 1.0f, 0.0f)), u.x);
    const float x01 = lerp(crust_hash(c + float3(0.0f, 0.0f, 1.0f)), crust_hash(c + float3(1.0f, 0.0f, 1.0f)), u.x);
    const float x11 = lerp(crust_hash(c + float3(0.0f, 1.0f, 1.0f)), crust_hash(c + float3(1.0f, 1.0f, 1.0f)), u.x);
    return lerp(lerp(x00, x10, u.y), lerp(x01, x11, u.y), u.z);
}
float lava_crust(float3 world, float footprint) {
    const float fade = saturate((kFlowCell / max(footprint, 1e-3f) - kFlowPixels) / kFlowPixels);
    if (fade <= 0.0f) {
        return 1.0f;
    }
    const float seconds = g_stage.z;
    const float3 q = world / kFlowCell + float3(0.37f, -0.21f, 0.29f) * (seconds * kFlowDrift / kFlowCell);
    const float n = (2.0f * flow_noise(q) + flow_noise(2.03f * q + 11.0f)) / 3.0f;  // 0 to 1, its mean a half
    return lerp(1.0f, 1.0f + kFlowSwing * (2.0f * n - 1.0f), fade);
}

// ---- A fire rod's body (an eye beamer's beam, the beams of a turning drum): a strand the game draws by an added
// picture of flame alone (kRtStrandFlame: one straight piece). That picture's gaps showed the floor through the fire,
// and over a blue tile the fire was pink. So the rod has a body under the flame: hot matter as thick as its line,
// pointed at its tips, as dense as the way the eye's ray has through it, and hidden where it lies behind a surface. Its
// hot middle is the flame's colour added twice, as the game's flames add up over each other (an orange flame's heart is
// yellow); its rim the flame's own. The game's flame runs over it.
static const float kRodDense = 6.0f;                     // how dense over a way as long as the rod is thick across: at 3 it had faint slanting stripes where the floor cuts it
static const float kRodRim = 0.9f, kRodCore = 3.2f;      // its light: at its rim, at its middle, over the stage's white
static float3 g_rod_light = float3(0.0f, 0.0f, 0.0f);    // in the display's encoding, times its share
static float g_rod_through = 1.0f;                       // what it lets through of what lies behind it
// Whether a rod's skin is seen, `at` a point of its middle line: nothing drawn there stands before it. Out of the picture it counts as seen.
bool rod_seen(float3 at, float r) {
    if (!(at.z < -1.0f)) {
        return true;
    }
    const int2 there = int2((float2(at.x, at.y) / -at.z - g_ray.yw) / g_ray.xz);
    uint width, height;
    g_factor.GetDimensions(width, height);
    if (any(there < 0) || there.x >= int(width) || there.y >= int(height)) {
        return true;
    }
    const float3 place = place_at(there);
    return !any(place) || length(place) > length(at) - r;
}
void rod_bodies(float3 dir, float far_) {
    [loop] for (uint n = 0u; n < g_grid.w; ++n) {
        const uint record = g_glow.x + n * 48u;
        const uint3 words = RT_WIDE3(g_drops, record + 32u);
        [branch] if ((words.y & kRtStrandFlame) != 0u) {
            const float4 middle = asfloat(RT_WIDE(g_drops, record));
            const RtSegment rod = rt_segment(words.z & 0xFFFFu);
            const float r = middle.w, turn = dot(dir, rod.way), square = max(1.0f - turn * turn, 1e-4f);
            // Where the eye's ray passes its middle line nearest, and how far from it; past its tip, from the tip.
            const float on = dot(rod.middle, rod.way), t = (dot(rod.middle, dir) - turn * on) / square;
            const float u = clamp(t * turn - on, -rod.half_, rod.half_);
            const float3 point_ = rod.middle + rod.way * u;
            const float nearest = max(dot(point_, dir), 0.0f);
            const float3 off = dir * nearest - point_;
            // Its tips run out to a point over two radii, and end where the line does: past it they came through the disc behind.
            const float taper = sqrt(saturate((rod.half_ - abs(t * turn - on)) / (2.0f * r)));
            const float across2 = dot(off, off) / max(r * r * taper * taper, 1.0f);
            if (!(across2 < 1.0f)) {
                continue;
            }
            const float half_ = r * taper * sqrt((1.0f - across2) / square), enters = max(nearest - half_, 0.0f);
            // What stands behind a surface is hidden, and what stands over one is as bright as the whole rod: it runs solid over the hub
            // its end sinks into. A rod on a disc's other side is seen nowhere along its line; there its middle line counts, or it
            // bulged through the disc as a leaf.
            float over = smoothstep(0.0f, max(0.25f * half_, 1e-3f), far_ - enters);
            [branch] if (over > 0.0f && far_ < nearest) {
                const float back = u > 0.0f ? -1.0f : 1.0f;
                over = rod_seen(rod.middle + rod.way * (u + 4.0f * back * r), r) || rod_seen(rod.middle + rod.way * (u + 8.0f * back * r), r)
                           ? over : over * smoothstep(-0.5f * r * taper, -0.25f * r * taper, far_ - nearest);
            }
            const float inside = (nearest + half_ - enters) * over;
            if (!(inside > 0.0f)) {
                continue;
            }
            const float through = exp(-kRodDense * inside * sqrt(square) / r);
            const float3 colour = asfloat(RT_WIDE3(g_drops, record + 16u)), fire = colour / max(max(colour.r, max(colour.g, colour.b)), 1e-6f);
            const float3 heart = rt_lin(saturate(2.0f * rt_enc(fire)));
            const float hot = smoothstep(0.0f, 0.6f, 1.0f - across2);
            const float3 light = lerp(fire * kRodRim, heart * kRodCore, hot);
            g_rod_light = g_rod_light * through + rt_tone(light) * (1.0f - through);
            g_rod_through *= through;
        }
    }
}

// kItemOffSeen's grey for a face turned `facing` to the sun.
float off_grey(float3 art, float facing) {
    return (kItemOffSeen + kItemOffSeenArt * sqrt(dot(art, float3(0.2126f, 0.7152f, 0.0722f)))) * (0.6f + 0.4f * facing);
}

void apply_put(uint2 id, float3 factor, float3 added) {
    factor *= g_rod_through;
    added = added * g_rod_through + g_rod_light;
#if NEBULA_RT_LENS
    if (g_lens_share > 0.0f) {
        factor *= 1.0f - g_lens_share;
        added = lerp(added, g_lens_seen, g_lens_share);
    }
#endif
    g_factor[id] = denoise_packed(factor);
    g_added[id] = denoise_packed(added);
}

// The landing cue (g_more.z bit 13; its line in g_pass_value, core::RtFrameInput::cue): on a face looking up against the
// drop, from above the feet to the drop's end, a disc as wide as the body, its edge widening with the fall as the drop
// light's (g_stage.w) and its shade fading toward the end. 1: no cue there.
// The cue's ground test (landing_cue): its ray starts kCueLift off the face and ends kCueClear under his feet.
static const float kCueLift = 0.5f, kCueClear = 5.0f;
// `sun_v`: the traced sun's visibility there (1 lit); where his real shadow already marks the ground the airborne cue
// gives way to it.
float landing_cue(int2 pixel, float3 normal, float sun_v) {
    const float3 place = place_at(pixel);
    const float4 feet = g_pass_value[0], way = g_pass_value[1];
    const float start = g_pass_value[2].x;
    const float3 off = place - feet.xyz;
    const float along = dot(off, way.xyz);
    const uint mode = uint(g_pass_value[2].y + 0.5f);
    const float shade = g_pass_value[2].z;
    if (place.z == 0.0f || along <= start || along > way.w || dot(normal, way.xyz) >= 0.0f) {
        return 1.0f;
    }
    // Airborne: none while he stands on this ground (his clearance over it, feet to face along his gravity).
    const float rise = mode == kCueClassic ? 1.0f : mode == kCueAirborne ? smoothstep(kCueGrounded, kCueWhole, along) : 0.0f;
    const float height = along - start;
    const float aside = length(off - along * way.xyz);
    const float wide = max(height * g_stage.w, 1.0f);
    const float under = 1.0f - smoothstep(feet.w - wide, feet.w + wide, aside);
    const float fade = 1.0f - saturate(height / max(way.w - start, 1.0f));
    const float strength = mode == kCueClassic ? kLandingCueClassic : kLandingCueAirborne * rise * saturate(2.0f * sun_v);
    // His own shadow: a soft disc, wider and weaker the higher he is, so a jump can be judged by it.
    const float clear_of = max(along, 0.0f);
    const float size = feet.w * kShadeWide + kShadeSpread * clear_of;
    const float disc = (1.0f - smoothstep(0.5f * size, 1.3f * size, aside)) * smoothstep(-kShadeAbove - 8.0f, -kShadeAbove, along) /
                       (1.0f + clear_of / kShadeHalf);
    float own = shade * disc;
    const float shaded = g_pass_value[2].w * (1.0f - saturate(sun_v)) * disc;
    [branch] if (shaded > own) {
        const float3 to_sun = rt_sun_about(normal);
        own = rt_through_of(place + normal * kCueLift + to_sun * kShadePast, to_sun, kRtFarAway, 0xFFFFFFFFu, kMaskSolid | kMaskCutout).x < 0.5f ? shaded : own;
    }
    const float take = max(strength * under, own) * fade;
    if (take <= 0.0f) {
        return 1.0f;
    }
    // On the first ground below him alone, as the game's shadow lands: back up the drop from the face toward his feet
    // (to kCueClear under them, his own body above that), anything solid on the way is a nearer ground that takes it.
    // A cue reaching past one floor (rt_glue.cpp kRtCueReach) laid him on each one under him.
    const float up = along - kCueClear;
    if (up > 0.0f && rt_through_of(place + normal * kCueLift, -way.xyz, up, 0xFFFFFFFFu, kMaskSolid | kMaskCutout).x < 0.5f) {
        return 1.0f;
    }
    return 1.0f - take;
}

// The light a surface gives by itself at a pixel, over what it sends back: its record's emission in its art there, by the very
// reading a ray's hit has (rt_shade.hlsli rt_hit_read), so a thing glows the same seen and mirrored. Few items have any.
float3 own_light(int2 pixel, uint item, uint triangle_) {
    float3 sent = float3(0.0f, 0.0f, 0.0f);
    if (item == 0u || triangle_ == 0xFFFFFFFFu) {  // no mesh the tracer reads
        return sent;
    }
    const uint at = g_at.x + (item - 1u) * kItemBytes;
    const uint4 w0 = RT_WIDE(g_items, at);
    const uint named = g_items.Load(at + 72u), glow = g_items.Load(at + 56u);
    // A wet record may be worn stone, whose coat shows the studio's light (rt_material.hlsli rt_is_worn).
    const bool gives = (named & kRtRecordFlag) != 0u ? (w0.y & kRtItemHot) != 0u || g_items.Load((named & ~kRtRecordFlag) * 64u + 40u) != 0u ||
                                                           (g_items.Load((named & ~kRtRecordFlag) * 64u + 24u) >> 31u) != 0u
                                                     : (glow >> 25u & 1u) != 0u || (w0.y & kRtItemArea) != 0u;
    [branch] if (gives && w0.z < kMeshNone) {
        const float3 ray = rt_eye_ray(g_ray, float2(pixel) + 0.5f);
        const RtCorners c = rt_corners(w0, RT_WIDE(g_items, at + 16u), g_items.Load(at + 40u), g_items.Load(at + 76u), g_items.Load(at + 88u), triangle_);
        const float2 none = float2(0.0f, 0.0f);
        const PbrExactHit hit = pbr_exact_hit(c.place[0], c.place[1], c.place[2], none, none, none, ray, float3(0.0f, 0.0f, 0.0f), float3(0.0f, 0.0f, 0.0f));
        RtHit h;
        g_thick_whole = true;  // lava's light from where the eye meets its relief, as the surface pass
        rt_hit_read(item - 1u, triangle_, hit.weight.yz, hit.t * length(ray), float3(0.0f, 0.0f, 0.0f), normalize(ray), abs(g_ray.x), h);
        g_thick_whole = false;
        sent = h.emission;
    }
    return sent;
}

// How far a lamp's face is over white (its record's emission: rt_material.hlsli rt_glow_shown); 1 for every other thing.
float glow_over(uint item) {
    const uint at = g_at.x + (max(item, 1u) - 1u) * kItemBytes, named = g_items.Load(at + 72u), flags = g_items.Load(at + 4u);
    if (item == 0u || (named & kRtRecordFlag) == 0u || (flags & (kRtItemHot | kItemSky)) != 0u) {
        return 1.0f;
    }
    const float3 shown = rt_glow_shown(pbr_shared_exponent(g_items.Load((named & ~kRtRecordFlag) * 64u + 40u)), flags);
    return max(max(shown.r, max(shown.g, shown.b)), 1.0f);
}

// The sun gathered and spread by the waves over a place under water (rt_common.hlsli caustic_there), its mean 1: read at the pixel in every
// frame, so it takes no filter. In the sun's visibility (rt_sun.hlsl g_sun_even) its running lines were averaged with where they had
// been, blurred as a shadow's edge is, and cut at 1: Beach Bowl's and Bonefin's beds lay in an even, dim light.
float3 sun_lines(float3 at, float3 normal) {
    uint item, triangle_;
    float2 where_;
    float way;
    const float3 toward = rt_sun_about(normal);
    if (rt_part(kPartTransmit) < 2u || !rt_water_nearest(at + normal, toward, kWaterLayer, kRtFarAway, item, triangle_, where_, way)) {
        return 1.0f.xxx;
    }
    // The pixel as it lies on the face, drawn out along a low look to four times its width at the most (rt_transmit.hlsl bed_sun).
    const float drawn = -at.z * sea_drawn_angle() / max(abs(dot(normalize(at), normal)), 0.25f);
    return caustic_there(item, triangle_, where_, at + normal + toward * way, way, drawn).xxx;
}

// The light on a pixel of a surface, all but the sun's: `body` what its body takes, the lamps', the sky's and the bounce's in one; `about` the sky's and the bounce's
// (where the denoiser has them in one, with the lamps'); `faces` what its faces see, over what they mirror. The denoiser's, or where another denoiser follows this
// frame's rays; the open sky where none ran.
struct Lit {
    float3 body, about, faces;
};
// `rough`: no face of it is smooth enough to show a bright thing as small as it is.
Lit lit_at(int2 pixel, float4 guide, bool rough) {
    Lit l;
    l.body = l.about = l.faces = max(g_sky_light.rgb, 0.0f);
    [branch] if ((g_pass.w & 2u) != 0u) {
        l.body = l.about = denoise_light(g_diffuse.Load(int3(pixel, 0)));
        l.faces = denoise_light(g_specular.Load(int3(pixel, 0)));
    } else {
        uint across, high;
        g_guide.GetDimensions(across, high);
        const int2 size = int2(across, high);
        float4 raw;
        if ((g_pass.w & 4u) != 0u && denoise_raw(g_indirect, g_guide, pixel, guide, size, false, true, raw)) {
            l.body = l.about = l.faces = max(raw.rgb, 0.0f);
        }
        if ((g_pass.w & 1u) != 0u && denoise_raw(g_lamps, g_guide, pixel, guide, size, false, true, raw)) {
            l.body += max(raw.rgb, 0.0f);
        }
        if ((g_pass.w & 128u) != 0u && denoise_raw(g_reflect, g_guide, pixel, guide, size, true, rough, raw) && raw.a > 0.0f) {
            l.faces = max(raw.rgb, 0.0f);
        }
        if ((g_pass.w & 64u) != 0u && denoise_raw(g_lights_spec, g_guide, pixel, guide, size, false, rough, raw)) {
            l.faces += max(raw.rgb, 0.0f);
        }
    }
    return l;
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
#if NEBULA_RT_LENS
    // Through a black hole's lens: the bent ray's light over the scene's (the sky's too) by its share (apply_put); in
    // place of it where whole. A pixel the tracer names no surface is the sky only where no draw stands there either: a
    // draw it leaves out (no item: a thin rim, a part drawn past its prepass) is as near as the scene's depth puts it, and
    // a hole behind it bends nothing (RTQA-048: one rim pixel of Flip-Swap's panels, its ray past the hole below them,
    // swallowed black). A depth-only item (the sky's dome) stays the sky.
    if (view == 0u && g_lens[0].w > 0.0f) {
        const float3 place = guide.a != 0.0f || g_item_map.Load(pixel).x == 0u ? place_at(pixel.xy) : float3(0.0f, 0.0f, 0.0f);
        const float far_ = length(place);
        const float3 dir = far_ > 0.0f ? place / far_ : normalize(rt_eye_ray(g_ray, float2(pixel.xy) + 0.5f));
        float3 seen;
        float share;
        if (rt_lens(dir, far_, id.xy, seen, share)) {
            g_lens_share = share;
            g_lens_seen = rt_tone(seen);
            if (share >= 1.0f) {
                apply_put(id.xy, 0.0f.xxx, 0.0f.xxx);
                return;
            }
        }
    }
#endif
    [branch] if (view == 0u && g_grid.w != 0u) {
        const float3 behind = guide.a != 0.0f || g_item_map.Load(pixel).x == 0u ? place_at(pixel.xy) : float3(0.0f, 0.0f, 0.0f);
        const float far_ = length(behind);
        rod_bodies(far_ > 0.0f ? behind / far_ : normalize(rt_eye_ray(g_ray, float2(pixel.xy) + 0.5f)), far_ > 0.0f ? far_ : kRtFarAway);
    }
    if (guide.a == 0.0f) {
        // The sky (the raster's) as the game draws it: its picture holds its own air.
        apply_put(id.xy, view == 1u ? float3(1.0f, 0.25f, 0.25f) : 1.0f.xxx, 0.0f.xxx);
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
    const float4 normals = g_normals.Load(pixel), material = g_material.Load(pixel), base = g_base.Load(pixel);
    const float3 smooth_ = rt_unoct(normals.rg);
    const uint flags = uint(material.b * 255.0f + 0.5f);
    const uint2 named = g_item_map.Load(pixel);  // its item and its triangle
    const uint own_item = named.x;
    // The sun's V as traced (g_pass.w bit 5); with its part off, unshadowed.
    const bool sun_traced = (g_more.z & 1u) != 0u, sun_known = (g_pass.w & 32u) != 0u;
    const float3 sun_v = sun_traced && sun_known ? saturate(g_sun_v.Load(pixel).rgb) : 1.0f.xxx;
    // What it is made of (rt_mirror.hlsli), as a ray finds it, the light on it and its specular picture. A thing that shows itself takes none of them but a clear
    // coat's mirror over its picture.
    const bool shows_itself = (flags & kSurfaceEmissive) != 0u, coated = shows_itself && (flags & 15u) == kClassGloss;
    const float3 look = normalize(rt_eye_ray(g_ray, float2(pixel.xy) + 0.5f));
    const bool toward = dot(smooth_, look) < 0.0f;  // its smooth normal faces the eye; else its flat face stands in
    PbrSurface made = (PbrSurface)0;
    PbrLook faces = (PbrLook)0;
    Lit falls = (Lit)0;
    float4 mirror = float4(0.0f, 0.0f, 0.0f, 1.0f);
    [branch] if (!shows_itself || coated) {
        const float3 n = toward ? smooth_ : rt_unoct(normals.ba);
        made = mirror_surface(own_item, material, base.rgb);
        faces = mirror_look(own_item, made, -dot(n, look), 0.0f, kRtFlat);
        falls = lit_at(pixel.xy, guide, min(made.roughness, faces.coat > 0.0f ? made.coat_roughness : 1.0f) >= 0.1f);
        [branch] if ((g_pass.w & 8u) != 0u && mirror_lit(flags) && (g_more.z & 128u) == 0u) {  // bit 7: the emitters alone
            mirror = rt_specular_picture(g_guide, g_normals, pixel.xy, guide, n, look, made, faces, falls.faces, falls.about,
                                         (sun_traced && sun_known ? sun_v : rt_untraced_v(falls.about)) * (1.0f - material.a));
        }
    }
    if (shows_itself) {
        // It shows itself; a hot body by its moving crust (lava_crust).
        const uint hot_item = own_item;
        float hot = 1.0f;
        const uint hot_flags = hot_item != 0u ? g_items.Load(g_at.x + (hot_item - 1u) * kItemBytes + 4u) : 0u;
        if ((hot_flags & kRtItemHot) != 0u) {
            const float3 hot_at = place_at(pixel.xy);
            hot = lava_crust(rt_wave_world(hot_at), length(hot_at) * abs(g_ray.x));
        }
        hot *= rt_item_lit(hot_flags);  // a part that is switched off shows nothing of the game's picture of it either
        // The game's picture first freed of the fog its draw laid, which was painted over the end of the console's reach: what
        // lies between the eye and a glow is the traced medium alone, the water's or the air's, as for every surface.
        const float3 glow_at = place_at(pixel.xy);
        const float4 fog = hot_item != 0u ? rt_fog_of(g_at.x + (hot_item - 1u) * kItemBytes, glow_at) : float4(0.0f, 0.0f, 0.0f, 0.0f);
        const float3 freed = hot / max(1.0f - fog.a, 0.05f), laid = -fog.rgb * fog.a * freed;
        // The game's picture of a lamp stops at the display's white; what its own light is over that (one number with its mirror image
        // and the light it gives) comes on top by the display's curve, so a bulb is brighter than a white wall and keeps its hue.
        const float over = glow_over(hot_item);
        float3 brighter = float3(0.0f, 0.0f, 0.0f);
        [branch] if (over > 1.0f) {
            const float3 own = own_light(pixel.xy, hot_item, named.y);
            brighter = max(rt_tone(own) - rt_tone(own / over), 0.0f);
        }
        // Switched off, it is the matte grey every other part is (below), in place of its picture.
        const float off = 1.0f - rt_item_lit(hot_flags);
        if (off > 0.0f) {
            brighter += off * rt_tone(off_grey(rt_lin(base.rgb), saturate(dot(smooth_, rt_sun_about(smooth_)))).xxx);
        }
        // Under water it comes to the eye through the water as every surface does (rt_eye_medium): its colour by what the
        // water lets through, and the water's light added.
        if (rt_eye_under()) {
            const bool air_traced = (g_pass.w & 16u) != 0u;
            const float4 air = air_traced ? rt_air_seen(g_scatter, g_wrap, float2(pixel.xy) + 0.5f, -glow_at.z) : float4(0.0f, 0.0f, 0.0f, 1.0f);
            // The water takes the glow's light by its luminance and kUnderGlowHue of its hue: a lava lake seen through a few
            // metres of Bonefin's sea stays orange-red, its light dimmed, where the water's own hue whole (its red taken
            // first) with the sea's colour added turned it mustard (the owner, 12-09).
            const float3 water_through = rt_enc(rt_water_view(length(glow_at)));
            const float3 through = lerp(dot(water_through, float3(0.2126f, 0.7152f, 0.0722f)).xxx, water_through, kUnderGlowHue) * rt_under_sight(length(glow_at));
            const float3 medium = rt_tone(rt_eye_medium(float3(0.0f, 0.0f, 0.0f), air, air_traced, glow_at));
            apply_put(id.xy, freed * through, medium + (laid + brighter) * through);
        } else {
            // Our air lies between the eye and a glow as it does every surface (rt_eye_medium): the picture by what it lets
            // through, its own light added, exact for a glow as bright as white. Without it a far glow stood out of the
            // haze at full strength.
            float3 air_through = 1.0f.xxx, haze = 0.0f.xxx;
            if ((g_pass.w & 16u) != 0u) {
                const float4 air = rt_air_seen(g_scatter, g_wrap, float2(pixel.xy) + 0.5f, -glow_at.z);
                air_through = rt_enc(saturate(air.a).xxx);
                haze = max(rt_enc(saturate(air.a) + max(air.rgb, 0.0f)) - air_through, 0.0f);
            }
            if (coated && (g_pass.w & 8u) != 0u) {
                // A painted surface under a clear coat (rt_surface.hlsl): its picture by the share the coat lets through (in
                // the display's encoding), the coat's mirror over it, both by the row's shine (1 a plain coat).
                const bool star = hot_item != 0u && rt_star(g_at.x + (hot_item - 1u) * kItemBytes);
                const float shine = star ? kRtStarShine : hot_item != 0u ? rt_optics(g_at.x + (hot_item - 1u) * kItemBytes).shine : 1.0f;
                const float3 through = (star ? 1.0f.xxx : pow(saturate(1.0f - (1.0f - saturate(mirror.a)) * shine), 1.0f / 2.2f)) * air_through;
                // The mirror's light is added to the picture's as light, by the colour the picture has there: laid on in the display's
                // encoding a dim blue mirror image took a gold star to pale yellow.
                const float3 body = rt_lin(base.rgb);
                const float3 mirrored = rt_tone(body + max(mirror.rgb, 0.0f) * shine * (1.0f - off)) - rt_tone(body);
                apply_put(id.xy, freed * through, (laid + brighter) * through + mirrored * air_through + haze);
            } else {
                apply_put(id.xy, freed * air_through, (laid + brighter) * air_through + haze);
            }
        }
        return;
    }
    const float turned = dot(smooth_, rt_sun_about(smooth_));
    // A furred skin (item word 15 bit 31, kLookFur: FurCtrl's shapes, rt_glue.cpp): the sun as its strands and the skin
    // between them take it, by the strands' cover of the eye's view (rt_fur.hlsli).
    const bool furred = own_item != 0u && (g_items.Load(g_at.x + (own_item - 1u) * kItemBytes + 60u) & kLookFur) != 0u;
    const float3 eye_place = place_at(pixel.xy);
    const float3 eye_way = dot(eye_place, eye_place) > 0.0f ? normalize(-eye_place) : smooth_;
    const float3 reached = sun_traced ? sun_v : float3(0.0f, 0.0f, 0.0f);
    // A face turned from the sun takes none of it, but for a thin
    // sheet (a leaf, a petal, a crown of leaves: PbrLook::behind), whose far side the sun lights (rt_sun.hlsl traces V from
    // that side), and for one where light wanders inside (skin, fruit, snow), whose shade's edge is soft and warm (PbrLook::wrap,
    // pbr_scattered_shadow), by the bend of the triangle shown. Its relief's own shadow (rt_surface.hlsl) is in no ray's way.
    const uint own_at = g_at.x + (max(own_item, 1u) - 1u) * kItemBytes;
    made.scatter = furred ? float3(0.0f, 0.0f, 0.0f) : made.scatter;  // the strands are over the skin
    const bool scatters = any(made.scatter > 0.0f);
    // Its look as its faces have it (`faces`), but for a sheet's thickness and what wanders inside it.
    const float thickness = own_item != 0u ? asfloat(g_items.Load(own_at + 68u)) : 0.0f;
    PbrLook shares = faces;
    [branch] if (scatters || furred || thickness != 0.0f || !toward) {
        shares = mirror_look(own_item, made, dot(smooth_, eye_way), thickness, scatters ? rt_item_bend(own_at, named.y) : kRtFlat);
    }
    const float3 v = pbr_scattered_shadow(reached * (1.0f - material.a), made.scatter);
    float3 light = falls.body;  // the lamps', the sky's and the bounce's light on it, in one
    float cue = 1.0f;
    if ((g_more.z & 8192u) != 0u) {
        cue = landing_cue(pixel.xy, smooth_, dot(v, kLuminance));
        [branch] if ((g_more.z & kRtPassCounts) != 0u) {
            rt_count_sum(33u, cue < 1.0f ? 1u : 0u);  // pixels under the landing cue
        }
    }
    const float3 colour = rt_lin(base.rgb);
    // The sun on a face square to it, and what the body shows of it (its fur's strands between the sun and the skin).
    float3 square = sun_traced ? rt_sun_light() * v : float3(0.0f, 0.0f, 0.0f);
    [branch] if (rt_eye_under() && any(square > 0.0f)) {
        square *= sun_lines(eye_place, smooth_);
    }
    float3 to_eye, to_sun;
    rt_in_frame(smooth_, eye_way, rt_sun_about(smooth_), to_eye, to_sun);
    const float3 sun_shown = furred ? shares.diffuse * rt_fur_facing(turned, dot(smooth_, eye_way)) : pbr_light_body(made, shares, to_sun) * kPbrPi;
    // The light as it falls, past white too (no console clamp at white): the display curve (rt_tone.hlsli rt_shoulder)
    // rolls a blazing sunlit face toward white keeping its hue, so the sun's highlights and the shade beside them keep
    // their whole range.
#if NEBULA_RT_LENS
    if (g_lens[0].w > 0.0f) {
        light += rt_accretion(place_at(pixel.xy), smooth_);
    }
#endif
    if (view != 0u) {
        const float3 shown = view == 1u ? (base.a > 0.5f ? float3(0.2f, 0.9f, 0.2f) : float3(0.2f, 0.3f, 1.0f)) * (0.4f + 0.6f * saturate(turned))
                           : view == 2u ? rt_lin(base.rgb)
                           : view == 3u ? (square * saturate(turned) + light) * 0.5f  // the sun's, and the sky's and the lamps'
                           : view == 5u ? max(mirror.rgb, 0.0f)
                           : view >= 6u ? ((g_pass.w & 4u) != 0u ? max(g_indirect.Load(pixel).rgb, 0.0f) : max(g_sky_light.rgb, 0.0f)) * 0.5f
                           : square * saturate(turned) * 0.5f;
        if (view == 1u) {
            apply_put(id.xy, 0.0f.xxx, rt_display(shown));  // the clear layer's walk shown
        } else {
            g_factor[id.xy] = denoise_packed(0.0f.xxx);
            g_added[id.xy] = denoise_packed(rt_display(shown));
        }
        return;
    }
    // The traced shading in place of the scene's: the diffuse by its share, the specular picture over it. A character
    // is shaded as the ground is, its colour by the traced sun, sky, bounce and lamps alone: the game's character rig
    // (a key that follows the camera, its program's lit channel doubled under it, up to 4.6 times in linear light)
    // made Mario a lit cut-out over the ground he stands on, in the Observatory and every stage (RTQA, Agent 7).
    // Skin takes the hue of the light that falls on it, as everything does. All of it by the closure's one sum (pbr_gather), as a
    // ray's hit is lit (rt_shade.hlsli rt_hit_lit); what its faces mirror is the specular picture's, or where none was made the
    // light from every side.
    const float3 around = light * cue;
    const float3 mirrored = (g_pass.w & 8u) != 0u ? max(mirror.rgb, 0.0f) * cue : pbr_mirrors(shares) * around;
    // A thin sheet's far side takes its own side's light (the radiance cache's), through it toward the eye by its `behind` and
    // `straight` shares; its near side's light here passed the face's own light through to itself (W5 thin-sheet
    // o.behind): leaves, petals and wings washed toward white. Read smoothly between the cache's cells and by no random
    // pick: no filter comes after this pass, and one cell drawn a frame (rt_rear_light, a ray's hit's way) boiled on every
    // sheet seen first hand, all of it new each frame (12-18, the Observatory's ring: 11 levels of 255).
    float3 rear = around;
    [branch] if (rt_has_rear(shares)) {
        rear = rt_sharc_find_smooth(place_at(pixel.xy), -smooth_, light);
    }
    float3 shaded = pbr_gather(made, shares, around, rear, float3(0.0f, 0.0f, 0.0f), float3(0.0f, 0.0f, 0.0f), rear,
                               sun_shown * (square * cue)) + mirrored;
    // (A furred skin shows no strands' highlight here: the shells drawn over it bring their own, fur.hlsl. With both it shone twice.)
    // Its own light over its lit face (a coin, a Power Star, an item block): read as a ray's hit reads it.
    shaded += own_light(pixel.xy, own_item, named.y);
    // A part the game holds switched off: nothing of the light's colour or mirrors, a matte grey read by its form.
    const float lit = own_item != 0u ? rt_item_lit(g_items.Load(own_at + 4u)) : 1.0f;
    shaded = lerp(off_grey(colour, saturate(turned)).xxx, shaded, lit);
    {
        const bool air_traced = (g_pass.w & 16u) != 0u;
        const float3 seen_at = place_at(pixel.xy);
        const float4 air = air_traced ? rt_air_seen(g_scatter, g_wrap, float2(pixel.xy) + 0.5f, -seen_at.z) : float4(0.0f, 0.0f, 0.0f, 1.0f);
        shaded = rt_eye_medium(shaded, air, air_traced, seen_at);
    }
    [branch] if ((g_more.z & kRtPassCounts) != 0u) {
        rt_count_sum(32u, dot(light + square * saturate(turned), kLuminance) < 0.98f ? 1u : 0u);  // pixels the traced light darkens
        rt_count_sum(34u, base.a > 0.5f ? 0u : 1u);                             // pixels shaded on the record's colour
    }
    // The one fog is the traced medium (rt_eye_medium): the game's own, a flat colour laid over the finished picture, is not.
    float3 shown = rt_tone(shaded);
    // pixels whose light or colour is not finite (a NaN or an infinity; apply_put's rt_finite shows them black)
    // Always counted, at no cost in a sound frame: only such a pixel writes the counter.
    [branch] if (!(rt_is_finite(light) && rt_is_finite(shown))) {
        InterlockedAdd(g_counters[52u], 1u);
    }
    // Matter Splatter's glow along the paint's edge, on a map part the paint shows (kItemClipped): the game lays its
    // blurred edge picture over the frame in the edge colour at the colour's alpha times the picture's (image_effect.hlsl
    // mode 5), then fills over everything else, so the glow stays on the parts shown, toward the paint's border and
    // their outline (RTQA-037 DarkRoom).
    if ((g_clip.z & kClipEdge) != 0u && own_item != 0u && (g_items.Load(g_at.x + (own_item - 1u) * kItemBytes + 4u) & kItemClipped) != 0u) {
        const float4 edge = asfloat(RT_WIDE(g_items, g_at.x + g_clip.x + g_clip.y * 64u));
        uint edge_width, edge_height;
        g_edge_picture.GetDimensions(edge_width, edge_height);
        const float2 half_texel = 0.5f / float2(max(edge_width, 1u), max(edge_height, 1u));
        const float2 uv = clamp((float2(id.xy) + 0.5f) / float2(width, height), half_texel, 1.0f - half_texel);
        const float glow = saturate(edge.a * g_edge_picture.SampleLevel(g_wrap, uv, 0.0f).a);
        rt_count_sum(57u, glow > 0.004f ? 1u : 0u);  // pixels under the clip areas' edge glow
        shown = lerp(shown, saturate(edge.rgb), glow);
    }
    apply_put(id.xy, 0.0f.xxx, shown);
}
