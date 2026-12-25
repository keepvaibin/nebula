// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What is seen through glass, crystal, ice and water, bent:
// one pass over the clear layer's pixels (the nearest water or glass in front of the opaque depth: core/rt_walk.h
// "primary-vis-clear"), where the clear layer's part is on (Medium and up).
//   Water, one medium: the eye's ray refracted at the surface (index 1.33) on to the bed (the nearest solid or cut-out
//     thing) or the body's own far face (an exit: refracted out there, then on into the scene), what that sends back by
//     the shared model (rt_hit_radiance: its sun traced), times T = exp(-a d) over the way d under water (pure water's
//     absorption at the stage's clear way and its particles' grey scatter, rt_water_view); plus the light the water
//     itself scatters back over that way in its own colour (rt_water_scattered: the sky and the sun by its visibility
//     at the surface). Out by the far face onto nothing solid: a body in the open (a ring, a ball of water) shows the
//     sky past it through its way, a far face many clear ways off (a sea over the void) is deep water; meeting neither
//     bed nor far face (an open sheet over the void) is deep too: d infinite, nothing seen, the water's colour whole. Where even the
//     surface's own face is not met again, no T: the programs composite the surface over the frame drawn behind it.
//   Glass, crystal, ice that is a body (its thickness, item word 17, at least kThinGlass: crystal and ice as measured;
//     clear glass only by a rt_materials.tsv row, the cook making it a shell): refracted in, traced inside against
//     the same instance's faces (blended, no culling) to its exit, refracted out (total internal reflection: turned back
//     inside, at most two inside segments, four on Ultra, one on Low), then on into the scene; exp(-sigma d) over the way inside,
//     sigma = -ln(colour) / thickness * kGlassTint. A crystal ball shows the scene upside down (row R3). Crystal (index
//     1.7 and over: always a body) traces each colour's own index (ior -+ kCrystalSpread for r, b): rainbow edges,
//     three paths, no noise, no filter (crystals are small on the screen). An air bubble in water is a body too.
//   A shell (thinner than kThinGlass: capsules, domes, bubbles, spheres, panes: hollow things are two
//     thin walls, what is inside is seen): walls that bend nothing that shows. Traced straight on; each wall crossed
//     takes the square root of the through-colour (half the body a face, as rt_seen_past_clear and let_through) to the
//     power 1 / cos_t, cos_t the refracted angle's cosine inside the wall (Snell: a slab's way is its thickness over
//     cos_t); the far wall (the instance's next face on the ray, before which a solid inside is seen) also 1 - F
//     (Schlick).
// Writes T: rgb the radiance that comes out through the surface toward the eye (what is seen, through the medium's
// absorption, and a water's own scattered light; no Fresnel of the first face: rt_clear.hlsl weighs it, F R + (1 - F) T),
// a its share over the opaque layer where traced (1; less at a shore's edge; a slab of ice: ice_lit_kept), 0 elsewhere (the pixel is left to the
// opaque layer). Water's refracted ray that slips past the bed
// (kBedWays) is aimed at the bed the depth holds behind the surface.
// Pass constants: g_pass.x 1 (the second layer), g_pass.y the checkerboard (rt_checker.hlsli), g_pass.z (real time)
// bit 0 the light on what the frame before showed is there to read (t18), g_pass.w the shading frame's first byte in t4.
#define NEBULA_RT_SHARC 1
#define RT_SHARC_SMALL 1  // rt_sharc.hlsli: held to kRtStartPassBytesMost of DXIL, as a pass made at the start
#if RT_TRANSMIT_PIXELS == 1 || RT_TRANSMIT_PIXELS == 2
#define RT_EYE_UNDER (RT_TRANSMIT_PIXELS == 2)  // rt_frame.hlsli rt_eye_under
#endif
#define NEBULA_RT_FALLS 1  // the stage's falls at t8 (rt_waves.hlsli fall_place)
#if !RT_TRANSMIT_REFERENCE && RT_TRANSMIT_PIXELS != 2
// The walk's looks read the shape of what they meet; the hit a walk shades is read whole by one
// read (rt_look_read's, transmit_pixel's): one copy of the material program in the pass (RTQA-051). The reference's
// paths read every hit; water seen from under it (transmit_under, one look shaded) reads its look's hit whole as it goes.
#define RT_LOOK_SHAPE 1
#endif
#include "rt_shade.hlsli"
#include "rt_sharc.hlsli"
#include "rt_checker.hlsli"
#include "rt_clear_tiles.hlsli"
#include "rt_sample.hlsli"
// The waterline and the falls' aeration (water_optics.hlsli comes in by rt_waves.hlsli): one model with the raster's water.
#include "../water/water_meniscus.hlsli"
#if RT_TRANSMIT_REFERENCE
#include "rt_reference_paths.hlsli"
#endif

Texture2D<float4> g_guide : register(t9);     // the second layer's guide (r its eye distance, a 0 where none)
Texture2D<float4> g_normals : register(t10);  // the second layer's normals
Texture2D<float4> g_motion : register(t11);   // the second layer's motion (w: the smooth surface's lift)
Texture2D<float4> g_sun_seen : register(t13); // the second layer's sun visibility V, where traced: filtered (rt_sun_soft.hlsl); the reference's raw
Texture2D<float4> g_layer_base : register(t14);  // the second layer's colour (rt_surface.hlsl g_base: a the game's alpha)
Texture2D<uint2> g_drawn_items : register(t17);  // the opaque layer's item map (g_item_map here is the second layer's)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);
#if !RT_TRANSMIT_REFERENCE
// The opaque layer's of the frame before, for a thing met behind the clear layer that it showed (transmit_light): its guide and the light on it, the
// lamps' and the bounce's in one (LightSeen).
Texture2D<float4> g_guide_before : register(t15);
Texture2D<uint> g_seen_before : register(t18);      // (g_pass.z bit 0)
Texture2D<float2> g_shape : register(t12);  // the second layer's smooth normal whole (rt_surface.hlsl g_shape)
#endif
#if RT_TRANSMIT_REFERENCE
Texture2D<float4> g_t_before : register(t12);               // the reference's T sums, the walk before's
Texture2D<float2> g_shape : register(t15);                  // the second layer's smooth normal whole (rt_surface.hlsl g_shape)
RT_FORMAT(rgba32f) RWTexture2D<float4> g_t_mean : register(u1);  // this walk's: rgb the mean, a the samples
#endif

static const float kThinGlass = 4.0f;      // units: thinner is a shell (a soap film, a dome's pane)
static const float kPaneGlint = 0.02f;     // a pane's inner face's least roughness for the sun's glint (rt_clear.hlsl kGlassGlint)
// A cut stone is always a body (RT-AAA spec, Optical Mode 1): refracted in by its facet, three colours at its index
// less and more kCrystalSpread (dispersion: rainbow edges), turned back inside by total internal reflection, out
// again. Its colour is its transmittance over its thickness (item word 17), or where the record gives none (a shell's
// 0) over its first chord inside. A solid met inside it before its far face (a coin, Star Bits, a mushroom, Mario in a
// cage) is seen along the eye's way bent kGemInteriorBend of the refraction's turn (a cut stone's facets each turn it
// its own way: bent whole the thing inside broke into shreds across the facets).
// A cut stone takes its item's tint of its hue (rt_records.h rt_gem; its cast's brightest channel whole) from what passes, once over its
// way whatever its size, and twice (kGemTurned) where the light turned back inside, or those facets were grey. A thing it holds is seen through kGemBefore of that, the part before it:
// dyed and veiled by the whole stone, a coin was green and Star Bits pale.
static const float kCrystalSpread = 0.025f, kGemInteriorBend = 0.05f, kGemBefore = 0.3f, kGemTurned = 2.0f;
// A globe (glass at water's index with a solid's thickness: the cook's mark for Snow Cap's, Melty Molten's and Space
// Junk's balls) is a hollow ball with a little world inside: a thin shell, which shows it upright and in its place. Bent
// as a solid ball of water, what it holds hung upside down and small under half a dark dome.
static const float kGlobeIor = 1.0f;
static const float kIcePaintLeast = 0.35f;  // a creature of ice: its paint never under this
// Water's refracted way against the drawn bed's (the depth's, along the eye's ray): a refracted ray bends toward the
// normal, so on any bed it meets it within a few times the eye's way under the surface; further, or not at all, it slipped
// past the bed (the water mesh's edge over a shore, a crack between the ground's meshes) and is aimed at the drawn bed.
static const float kBedWays = 4.0f, kBedSlack = 30.0f;
// The drawn bed is ground, never a swimmer or a fish: where the depth holds one behind the surface, a bent look that goes
// on past it to the floor is the true view, and one aimed at it laid a second Mario over the bent one. Item word 1
// (rt_glue.cpp kRtItemDynamic).
static const uint kItemMoves = 1u << 26u;
// A look past something that moves starts again this far before what stands behind it, or this far behind it over the open.
static const float kMoverBack = 2.0f, kMoverPast = 200.0f;
static const float kGlassTint = 1.0f;      // 13.2: the art's whole tint at the thickness (was 0.5)
static const float kSeenReach = 4000000.0f;
// The path-traced reference's turns inside a body (RTQA-050): total internal reflection followed on, never ended by the
// real-time walk's rule (kPanesLow or kPanesHigh panes, water_optics.hlsli, then the sky's mean): its crystal bevels
// are light bounced inside the stone.
static const uint kRefInsideSegments = 64u;
// A wall of a gem crossed at a slant: its way through it a wall over the cosine, the cosine at least kGemGrazeLeast
// (a sheet seen edge-on is a wall 4 times its own, not endless).
static const float kGemGrazeLeast = 0.25f;
// Water left by its own far face onto nothing: under kThroughWays clear ways inside, a body in the open seen through;
// past kBottomlessWays, a sea over the void, deep (rt_water_view keeps under a tenth of the green past 2).
static const float kThroughWays = 1.5f, kBottomlessWays = 4.0f;
// Water over a bed that sends back less light than the water itself does where it is deep shows its own light in place of it: from
// kDeepFrom units under the surface on, whole at kDeepWhole. The rock under a shore is painted black toward its lower end and ends there:
// it stood in the Star Festival's moat as a black polygon. A lit bed is brighter than the deep and stays as clear at any depth. A ball of water
// has no such shore: what lies in it is its core, seen by its way alone (rt_sea.hlsli water_ball). By this rule Bonefin's was gone.
static const float kDeepFrom = 100.0f, kDeepWhole = 900.0f;
float3 deep_over(float3 through, float3 endless, float down) {
    const float3 weight = float3(0.2126f, 0.7152f, 0.0722f);
    return lerp(through, endless, smoothstep(kDeepFrom, kDeepWhole, down) * saturate(1.0f - dot(through, weight) / max(dot(endless, weight), 1e-4f)));
}
// A ring of water along a rail (Sea Slide's OceanRing, the surfing courses) is the stage's own water, as clear as any: its
// colour comes of the way through it alone (the owner, 12-08 and 12-21: clear with a slight cyan, never bluer). Its sheet is
// drawn with no underside: seen from above with nothing solid under it, it is a slab kTubeDepth deep over the open, and the
// look goes on out of its far side to what lies below. Deep enough that thin water over the sky takes some red from it
// and reads a slight cyan by its own absorption: at 700 it took so little that the slides read grey-white.
static const float kTubeDepth = 1400.0f;
// A wave's face turned to the sun takes in more of it than the still water does, one turned away less, and the water under each
// sends back as much more or less: the swell's own light and shade. By this share of the change of the sun's cosine.
static const float kWaveSunlit = 1.2f;
static const uint kFallLooks = 2u;  // a fall's looks a pixel (main: fall_side)
// Under water, the window's rim: the Fresnel share from inside averaged over the waves' spread of cosines, kWindowSoft
// of the cosine at least and kWindowSoftMost at most (the window's and the mirror's looks each by R1: main).
static const float kWindowSoft = 0.02f, kWindowSoftMost = 0.12f;
static const float kUnderTurnPixels = 24.0f;  // how far the slopes it hides blur what is seen out of it, pixels
// The looks from under water, the mirrored one down to the bed and the one out into the air, are turned by the waves that fold nothing they
// show (water_under_faces), as for a look that meets the surface no lower than this cosine. By every wave each pixel looked at another thing:
// Mario and the bed in the surface were a cloud of coloured grains. The shorter waves still show by how much of each look the surface gives.
static const float kUnderLow = 0.3f;
// The window out may fold what it shows, as a rippled surface does: its waves go down to this share of those that would keep it whole. By the whole
// ones alone the surface from below was a flat pane; by every wave it was a grain of scraps.
static const float kWindowBend = 0.25f;
static const float kUnderGlow = 0.12f, kUnderGlowWide = 0.05f;
static const float kUnderSunTurn = 0.004f;  // the sun's lights in the surface: by all but the waves a pixel or two wide
// The ray cone's refracted spread (ray cones' curvature term, below) at most this many pixels' angles: where the
// normal turns sharply between neighbours (a crest's edge, a fall's rib, two triangles of a coarse sheet) the cone
// otherwise took the whole turn, and the bed's texture switched between its finest level and a blur from one pixel to
// the next along the turn: diagonal lines and flow stripes over Beach Bowl's lagoon and down the falls. Counted in the
// pixel's own angle, the same at 1440p and 4K.
static const float kConeTurnPixels = 8.0f;
static const float kGlassPale = 0.35f, kGlassDyed = 0.7f;  // glass art's saturation as displayed (transmit_filter)
// A gem's hue, pure: its colour's brightest channel whole and its darkest taken out, so that every gem's tint is as strong as the
// next one's however pale its paint is; a grey one has none.
float3 gem_hue(float3 colour) {
    const float high = max(colour.r, max(colour.g, colour.b)), low = min(colour.r, min(colour.g, colour.b));
    const float spread = (high - low) / max(high, 0.002f);
    return clamp(lerp(float3(1.0f, 1.0f, 1.0f), (colour - low) / max(high - low, 1e-4f), smoothstep(0.03f, 0.15f, spread)), 1e-4f, 1.0f);
}
// How much of its hue a clear stone shows. gem_hue takes a hue's direction alone, so a pale row dyed a stone as deep as a strong one
// (Battlerock's crystal round the Luma): from kGemPaleAll of saturation up it is all of it, as every cage's, below that as pale as its
// row says, none at kGemPaleNone.
static const float kGemPaleNone = 0.10f, kGemPaleAll = 0.29f;
float gem_tint_share(float high, float low) {
    return saturate(((high - low) / max(high, 0.002f) - kGemPaleNone) / (kGemPaleAll - kGemPaleNone));
}
// How much of its green a clear cyan stone keeps under a blue sky: the game's stones let the sky behind them through, so the same stone is mint
// in a garden under white clouds and deep blue over a gold planet in a blue night (all of it where the sky is no bluer than green).
float gem_place_blue(float3 look) {
    const float3 mean = max(rt_sky_mean(), 0.0f), there = max(rt_sky_picture(look), 0.0f);
    const float a = mean.b > 1e-5f ? mean.g / mean.b : 1.0f, b = there.b > 1e-5f ? there.g / there.b : 1.0f;
    return lerp(1.0f, saturate(min(a, b)), 0.7f);
}
// The filter colour a clear thing passes, in linear light at its own thickness (`layer`: the clear layer's colour at
// the pixel, rt_surface.hlsl g_base). The record's configured tint where the review or its family gives one (item
// word 15 bits 0-7, the tint keep: a crystal's or a glass sphere's cast, 0.55 0.88 1.0) and the game's live paint is
// not the colour shown (no program: the layer is the record's colour times the mesh's map and vertex colour): the
// configured cast is the material's whole tint. Taken through the mesh's own colour, the warm vertex colour and map of
// crystalbox read the crystals yellow-white over Koopa Jr.'s deck and in Hell Prominence (RTAAA-002), where the cast
// is cyan. A crystal's configured colour is its transmittance at its thickness, whole (the spec's cool cyan-teal
// 0.55 0.88 1.0): a cut stone's colour is its body's absorption. At the tint keep's share (0.15) the cast was 0.93 0.98
// 1.0 through the stone, white, and the crystals took the colour of the warm deck behind them (1.60 of RT off on the
// Koopa Jr. bow, m9 and the first probe). Glass keeps the keep's light cast (Snow Cap's globe: the owner's light
// cyan, the disc inside green). Else the pixel's own colour where the layer knows it (Gusty Garden's Star Bit crystal
// by its vertex colour, RTQA-002, where a program paints it), else the record's.
float3 transmit_filter(uint at, float4 layer, bool crystal) {
    const bool configured = (g_items.Load(at + 60u) & 255u) != 0u;
    const bool live_paint = layer.a > 0.5f * (kRtLayerOwn + kRtLayerPaint);
    const bool own = layer.a > 0.5f * kRtLayerOwn && (live_paint || !configured);
    if (crystal) {
        // The stone's hue at its brightest channel whole: the art's brightness is the game's light and paint, its hue
        // the stone's absorption (a crystal's colour is what it takes, not how dark it is drawn). Its configured cast
        // first, whatever the game paints over it (a cage's program paints the copy of the frame it is drawn over, which
        // the tracer does not lay: through that paint the crystals read cream); else the pixel's own colour; else white.
        const uint colour = g_items.Load(at + 48u);
        // A black or white row is no cast (no stone passes nothing: the green warp star's; a row that only says how clear
        // says no hue: the Observatory's door jewels, which by their rows' white went white): the pixel's paint instead.
        const bool blank = clear_blank_row(colour);
        const float3 art = configured && !blank ? rt_lin(float3(float(colour & 255u), float(colour >> 8u & 255u), float(colour >> 16u & 255u)) / 255.0f)
                           : own || (blank && layer.a > 0.5f * kRtLayerOwn && max(layer.r, max(layer.g, layer.b)) > 0.04f) ? rt_lin(layer.rgb)
                                                                            : float3(1.0f, 1.0f, 1.0f);
        return clamp(art / max(max(art.r, max(art.g, art.b)), 0.002f), 1e-4f, 1.0f);
    }
    const float ior = rt_clear_ior(at);
    const uint colour = g_items.Load(at + 48u);
    // A row's cast is its colour; a white one says only how clear and a black one nothing, and the art keeps the colour
    // then (the Observatory's pink walkway, whose row is a pane's; the blue ice blocks).
    const bool cast_given = configured && !clear_blank_row(colour);
    const bool painted = own || (!cast_given && layer.a > 0.5f * kRtLayerOwn);
    const float3 cast = painted ? rt_clear_through_art(at, rt_lin(layer.rgb)) : rt_clear_through(at);
    if (cast_given || ior < kRtAirMost || ice_by_index(ior)) {
        return max(cast, 1e-4f);  // a row's cast, an air body, ice
    }
    // Dyed glass (the Observatory's walkways, a green star): where its art is a saturated colour, what it passes is that
    // hue with its brightest channel whole, as a dye takes the other two. Pale art keeps the light cast (a window, a
    // dome): by that cast alone every colour of glass went white.
    const float3 art = layer.a > 0.5f * kRtLayerOwn ? layer.rgb
                                                    : float3(float(colour & 255u), float(colour >> 8u & 255u), float(colour >> 16u & 255u)) / 255.0f;
    const float bright = max(art.r, max(art.g, art.b));
    const float dyed = bright > 0.1f ? smoothstep(kGlassPale, kGlassDyed, 1.0f - min(art.r, min(art.g, art.b)) / bright) : 0.0f;
    const float3 lin = rt_lin(art);
    return max(lerp(cast, lin / max(max(lin.r, max(lin.g, lin.b)), 0.002f), dyed), 1e-4f);
}
// The least light about a bed `way` units under water, the sun's visibility at the surface `sun_v` (transmit_shade):
// the light the water over it scatters back down (as much as that way of it sends up toward the eye, rt_water_scattered:
// none over a wet shore, the deep water's whole over a deep bed); its sky and bounce light the radiance cache's.
// By the deep water's whole over every bed, Beach Bowl's shallows took a cyan fill over their yellow sand: a pale mint
// veil 1.2 to 1.3 times the converged path tracer's clear shallows (G-PT, lk-drop-jump's lower tiles, m12 and m13
// alike). With half the sun's light besides as diffuse light under water (the waves do not spread it: they focus and
// part it, bed_caustic's mean 1), the shallows' sand stood 1.4 times the path tracer's and whiter, its blue lost
// (RTAAA-029, m18).
float3 under_fill(float way, float3 sun_v) {
    return rt_water_scattered(way, sun_v);
}

// Schlick's F of a face of index `ior` crossed at cosine `c`.
float transmit_fresnel(float ior, float c) {
    const float r = (ior - 1.0f) / (ior + 1.0f);
    const float g = 1.0f - saturate(c);
    return r * r + (1.0f - r * r) * g * g * g * g * g;
}

// The cosine of the refracted angle inside a face of index `ior` met at cosine `c` from air (Snell): never 0 for an
// index over 1, so a slab's way thickness / cos_t stays finite at any slant.
float transmit_cos_inside(float ior, float c) {
    const float s = saturate(1.0f - c * c) / max(ior * ior, 1.0f);
    return max(sqrt(max(1.0f - s, 0.0f)), 1e-4f);
}

// One look of the walk below: what a ray from `from` along `dir` meets. `solid`: the nearest solid or cut-out thing
// before `reach` (a body's far wall), whatever its class, met or not (met false: nothing there); else the ray seen on
// to kSeenReach as the reflections pass's rays see (a clear thing on the way seen through, not shaded as a wall:
// rt_shade.hlsli rt_look), `far_` its way to the first thing met (kSeenReach where none). Its light is
// transmit_shade's, the walk's one shading call.
struct TransmitLook {
    float3 from, dir;  // the ray (the reference traces its paths along it)
    bool met;          // `solid`: a thing within reach
    bool moving;       // what it met is a character or a moving part
    float far_;
#if !RT_TRANSMIT_REFERENCE
    RtLook l;
#endif
};
// A code-drawn sea's pixel: its looks pass a solid drawn after the frame it shows (transmit_look).
static bool g_past_copy = false;
static const uint kPastCopyLooks = 3u;
// A fall's look through its sheet: past no clear face (the fall's own white water is its aeration's, transmit_pixel).
static bool g_look_bare = false;
// `waters`: a solid look that still passes water's surfaces (a glass shell's or body's inside: Snow Cap's water sphere in its
// globe, RTAAA-024; looked for no water, the walk went on to the far wall past it).
// Where a look begins its search for bubbles: past the water's surface for a ray from above it (nearer, the eye saw them).
static float g_bubble_from = 0.0f;
static bool g_bubble_water = false;  // the water's own walk: its bubbles are air in water
static bool g_bubble_seek = false;   // a walk that is no bubble's own (a bubble's look starts inside it and met its own far side)
// A bubble on a look's way, met from outside and laid over what lies past it: what it mirrors, its share of the light, and the sun's
// point on it. In water it is air (rt_bubble.hlsli): past 48.6 degrees its rim mirrors whole, and that ring is how it is seen.
void transmit_bubble(float3 from, float3 dir, float reach, bool in_water, inout float3 added, inout float3 tint) {
    uint item, triangle_;
    float2 where_;
    float t;
    if (!rt_nearest_bubble(from, dir, g_bubble_from, reach, item, triangle_, where_, t)) {
        return;
    }
    RtHit h;
    rt_hit_read_shape(item, triangle_, where_, t, from, dir, h);
    const float3 n = dot(h.ns, dir) < 0.0f ? h.ns : -h.ns;
    const float ior = rt_clear_ior(g_at.x + item * kItemBytes);
    const float f = rt_fresnel_seen(in_water ? 1.0f / kRtWaterIor : max(ior, 1.0f), -dot(n, dir));
    const float3 mirrored = reflect(dir, n);
    float3 glint = float3(0.0f, 0.0f, 0.0f);
    if (rt_sun_traced()) {
        glint = max(g_sun_light.rgb, 0.0f) * (pow(saturate(dot(mirrored, rt_sun_about(n))), in_water ? 60.0f : 300.0f) * 4.0f);
    }
    // In water what a rim mirrors is the water itself, lighter toward the sky: the whole sky there ringed every bubble in white.
    float3 seen = rt_sky_light(mirrored);
    if (in_water) {
        const float upness = dot(g_up.xyz, g_up.xyz) > 0.25f ? dot(mirrored, normalize(g_up.xyz)) : 0.0f;
        const float3 deep = rt_water_body() * (g_sky_light.rgb + max(g_sun_light.rgb, 0.0f) * 0.25f);
        seen = lerp(deep + 0.35f * seen, seen, smoothstep(-0.2f, 0.9f, upness));
    }
    added = f * seen + glint + (1.0f - f) * added;
    tint *= 1.0f - f;
}

TransmitLook transmit_look(float3 from, float3 dir, float reach, float cone, bool solid, bool waters = false) {
    TransmitLook k;
    k.from = from;
    k.dir = dir;
#if RT_TRANSMIT_REFERENCE
    // The reference: the distance as the pass takes it (a looking ray's measured to the dome as well);
    // what it meets by path tracing (transmit_shade).
    uint met_item, met_triangle;
    float2 met_where;
    k.met = rt_closest(from, dir, solid ? reach : kSeenReach, solid ? kMaskSeen : kMaskSeen | kMaskSky,
                       met_item, met_triangle, met_where, k.far_);
    if (!k.met && !solid) {
        k.far_ = kSeenReach;
    }
    k.moving = k.met && (g_items.Load(g_at.x + met_item * kItemBytes + 4u) & kItemMoves) != 0u;
#else
    // Through a code-drawn sea (g_past_copy), on past a solid the game draws after the frame it shows through it
    // (kRtOpticsPastCopy: an ocean ring's pipe), at most kPastCopyLooks times.
    const float whole = solid ? reach : kSeenReach;
    float run = 0.0f;
    float3 at_ = from;
    float3 tint = 1.0f.xxx, added = 0.0f.xxx;
    [loop] for (uint again = 0u; again < kPastCopyLooks; ++again) {
        // A fall's look (g_look_bare) past no glass face but through water's surfaces: through the lip of a fall the
        // river behind it is seen, its surface mirroring the sky. Past no clear face at all, the look met the river's
        // bed under it as if dry, a navy band along the top of Beach Bowl's fall where the game paints it bright.
        g_look_no_glass = g_look_bare;
        g_look_eye = true;  // seen through: the drawn sky
        k.l = rt_look(at_, dir, max(whole - run, 1.0f), cone, solid && !waters ? 0u : kClearFaces, !solid);
        g_look_eye = false;
        g_look_no_glass = false;
        if (!g_past_copy || !k.l.hit || (g_items.Load(g_at.x + k.l.h.item * kItemBytes + 92u) & kRtOpticsPastCopy) == 0u ||
            again + 1u == kPastCopyLooks) {
            break;
        }
        const float skin = max(0.003f * length(k.l.h.at), 0.5f);
        run += k.l.far_ + skin;
        added += tint * k.l.added;
        tint *= k.l.tint;
        at_ = k.l.h.at + dir * skin;
    }
    k.l.far_ += run;
    k.l.added = added + tint * k.l.added;
    k.l.tint *= tint;
    k.met = k.l.met;
    k.moving = k.l.hit && (g_items.Load(g_at.x + k.l.h.item * kItemBytes + 4u) & kItemMoves) != 0u;
    k.far_ = k.l.far_;
    // Bubbles stand in the blended layer, which this look's solid walk passes: the nearest before what it ended on.
    if (g_bubble_seek && !g_look_shells && !g_look_bare) {
        // With the eye under water a look is in it, but for the one out through the surface (it leaves a water item).
        transmit_bubble(from, dir, k.far_ > 0.0f ? k.far_ : whole, g_bubble_water || g_look_under || (rt_eye_under() && g_water_left == 0xFFFFFFFFu),
                        k.l.added, k.l.tint);
    }
#endif
    return k;
}

// What of the sun's light crosses the surface into the water at cosine `mu` in air (1 - F, Schlick at 1.333's 0.02).
float water_entry(float mu) {
    const float g = 1.0f - saturate(mu);
    return 1.0f - (0.02f + 0.98f * g * g * g * g * g);
}

// A still pool (rt_sea.hlsli still_pool). Its net is drawn as its waves gather light kPoolFocus units down: over its few metres they gather it
// nowhere, and the net was an even grain. The light its water sends back is gathered as the floor's is (kPoolNet of it).
static const float kPoolFocus = 800.0f;  // by no disc: where the sky lights a stage its sun is as wide as the sky, and blurred the net away
static const float kPoolNet = 1.0f;

#if !RT_TRANSMIT_REFERENCE
// A bed under water as the light there meets it (bed_light). Everything that enters the water travels within Snell's
// cone about the surface's normal (48.6 degrees at 1.333: the whole sky and the sun refracted into it), spread further
// by the waves' facets and the water's forward scattering: a bed is lit from overhead, as by a wide area light. A
// Lambertian face under such a light takes it by the light's mean direction over its tilt: its normal leans toward the
// surface's by kBedLean (the bent normal: a steep face, the island's skirt where it drops to the sea floor, as lit as
// the sand beside it is, less by what it turns away). The floor about a steep face lights it too: what the lit sand
// sends back up, (1 - n.up) / 2 of the floor's view, by the floor's albedo (the face's own colour: the skirt is the
// floor's sand), under the sun's light refracted into the water (its cosine there, sqrt(1 - (1 - mu^2) / 1.333^2)) and
// the water's absorption over the way.
static const float kBedLean = 0.5f;
static const float kWaterIndex = 1.333f;

// The way toward the sun under water, the surface's normal `up` (unit, toward the air): Snell's law, the tangential part
// over the index, the normal part what makes it unit (a low sun stands high in the water: 40 degrees up in air, 63
// under). Zero where the sun is under the surface's horizon.
float3 water_sun(float3 up) {
    const float mu = dot(rt_sun_about(up), up);
    if (mu <= 0.0f) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float3 across = (rt_sun_about(up) - up * mu) / kWaterIndex;
    return across + up * sqrt(saturate(1.0f - dot(across, across)));
}


// The sun's visibility at a bed `depth` units under the surface (along `up`): up the refracted way `toward` to the
// surface, then on in air by the surface's (`surface_v`); the water over that way where the sun pass counts what blended things
// let through (rt_hit_sun's let_through). Traced along the sun's way in air from the bed, as a dry surface's is, the
// island's own skirt cast its shadow over twice as far across the sea floor and drew a dark band along every shore.
// The light's power through a level area is kept across the surface (less what it mirrors): the beam narrowed into the
// water's steeper way is brighter across it by mu / mu_water, which the visibility carries (a level bed takes the sun's
// light by mu (1 - F), as it would in air, less the mirror's share).
// The waves' caustics on it (bed_caustic): the sun's light focused and spread by the surface where its refracted way
// crosses it, `water` the body's (sea_water). Analytic refractive caustics, as rt_common.hlsli caustic_there takes them
// for a ray that crosses a water face: the map from the surface to the bed along the refracted way moves a point by
// depth (1 - 1 / 1.333) times the surface's slope, so its Jacobian is I + c H (H the waves' curvature there:
// rt_sea.hlsli sea_curvature) and the light on the bed is 1 / |det(I + c H)| (bright lines where the waves focus it,
// darker between, its mean 1), the waves under the sun's disc at that depth filtered out. It comes in over the first
// kCausticShore units (a wet shore shows none) and fades with the water's clear way (a deep bed takes the light even).
// Seen through the surface from above, the bed took the sun with no caustics at all: only beds the eye met under water
// showed them (RT-AAA spec, Subsystem 4.1).
// `drawn`: how wide the finest wave drawn there is (sea_drawn_angle). Lines finer than kCausticDrawn of it are not drawn: read through,
// each pixel took one place of a net it could not hold, and Beach Bowl's shallows were a field of bright dots and scratches.
static const float kCausticShore = 40.0f, kCausticPeak = 4.0f;
// `disc`: how wide the light's own body blurs them there.
float bed_caustic(float3 surface_at, float3 up, float depth, SeaWater water, float drawn, float disc) {
    const float fade = kCausticShown * exp(-depth / rt_water_clear()) * smoothstep(0.0f, kCausticShore, depth);
    if (!(fade > 1e-3f)) {
        return 1.0f;
    }
    g_sea_smooth = true;
    const float3 h = sea_curvature(water, rt_wave_world(surface_at), rt_world_dir(up), max(disc, kCausticDrawn * drawn), depth);
    g_sea_smooth = false;
    const float c = depth * (1.0f - 1.0f / kWaterIndex);
    const float det = (1.0f + c * h.x) * (1.0f + c * h.z) - c * c * h.y * h.y;
    const float focus = min(1.0f / max(abs(det), 1.0f / kCausticPeak), kCausticPeak);
    return lerp(1.0f, focus, fade);
}
// The waves' net on a bed the sun does not reach (a cave's floor, a night's pool), by kShadeNet: what light there is comes down
// through the surface too. Without it Freezeflame's cave water showed no wave at all, over a floor that lay still. None is added where the sun is.
static const float kShadeNet = 1.0f;
// The bed's sun ray (`toward` its way refracted into the water, not 0): from the bed to the surface above it.
void bed_sun_way(RtHit h, float3 up, float3 toward, float depth, out float3 from, out float to_surface) {
    to_surface = max(depth, 0.0f) / max(dot(toward, up), 0.05f);
    from = rt_off(h.at, dot(h.ng, toward) < 0.0f ? -h.ng : h.ng);
}
// The sun on the bed, `v` what its ray met on its way to the surface let through (bed_sun_way's ray, the walk's one sun
// shadow ray).
float3 bed_sun(float3 up, float3 toward, float depth, float3 v, float3 surface_v) {
    const float rise = max(dot(toward, up), 0.05f);
    const float to_surface = max(depth, 0.0f) / rise;
    // On in air: the surface's own sun visibility (the sun pass's, filtered: rt_sun_soft), not one ray from where the
    // refracted way comes up, whose hard edge drew a jagged dark ribbon over a shore's shallows.
    v *= surface_v;
    if (rt_part(kPartSun) >= 3u) {
        v *= rt_water_absorb(to_surface);
    }
    const float mu = dot(rt_sun_about(up), up);
    return v * (mu * water_entry(mu) / rise);
}
// The bed's normal as the water's light meets it (kBedLean). For the bed's shading alone: where a ray leaves the bed and which of the
// radiance cache's cells is its own go by the bed's own normal. Put in its place before those, the lean read the cache for
// another face and let the lamps' rays leave along it.
float3 bed_leaned(float3 ns, float3 up) {
    const float3 leaned = ns + up * kBedLean;
    return dot(leaned, leaned) > 1e-6f ? normalize(leaned) : ns;
}
float3 bed_light(RtHit h, float3 up, float way, float3 sun_v) {
    const float3 ns = h.ns;
    const float rise = dot(ns, up);
    const float mu = saturate(dot(rt_sun_about(up), up));
    const float3 down = g_sun_light.rgb * sun_v * (mu * water_entry(mu)) * rt_water_absorb(way);  // the sun's light on the floor
    return rt_lin(saturate(h.base)) * down * (0.5f * saturate(1.0f - rise) / 3.14159265f);  // RtHit::base is encoded
}
#endif

// The water's medium (audit 03 §5.4): Beer-Lambert absorption sigma_a, scattering sigma_s with Henyey-Greenstein's
// forward lobe g, and its index, per unit. The stage's pak gives its body's (NFLD v1, fluid_pack.rs; core/rt_walk.cpp
// puts them in the pass constants: g_pass_value[1] sigma_a and g, g_pass_value[2] sigma_s and the index), held to the
// stage's clear way and the calibrated water's hue bounds (water_optics.hlsli clear_medium: clearer, never bluer);
// with none given, the calibrated water itself (rt_water_view's absorption and particles).
struct WaterMedium {
    float3 sigma_a;
    float3 sigma_s;
    float g;
    float ior;
};
WaterMedium water_medium() {
    const float4 a = g_pass_value[1], b = g_pass_value[2];
    const bool given = a.y > 0.0f && b.w >= 1.0f && rt_is_finite(a) && rt_is_finite(b);
    const ClearMedium c = clear_medium(a.xyz, b.xyz, rt_water_clear(), given, rt_water_ratio(), rt_water_particle_ways());
    WaterMedium m;
    m.sigma_a = c.sigma_a;
    m.sigma_s = c.sigma_s;
    m.g = given ? clamp(a.w, -0.99f, 0.99f) : kScatterG;
    m.ior = given ? b.w : kWaterIor;
    return m;
}
// Toward the sun from under a surface of normal `n` (toward the air) and index `ior`: its direction refracted into the
// water (Snell); none where the sun is below the surface's horizon.
float3 water_sun_toward(float3 n, float ior) {
    const float mu = dot(rt_sun_about(n), n);
    if (mu <= 0.0f) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float3 across = (rt_sun_about(n) - n * mu) / ior;
    return across + n * sqrt(saturate(1.0f - dot(across, across)));
}
// What `way` units of the water let through of a picture seen through it: Beer-Lambert over its absorption and its
// particles' scattering (with no medium given, rt_water_view's exactly), at the stage's share of its hue (rt_water_hue:
// a grey loss where the game's water has none).
float3 water_through(WaterMedium m, float way) {
    return rt_water_hue(exp(-m.sigma_a * max(way, 0.0f))) * exp(-m.sigma_s * max(way, 0.0f));
}
// Water the eye looks down through reads with a slight cyan however thin it is (the owner: totally clear, a slight cyan tint): its absorption is taken over
// kThinWaterWay units at least, a fall's sheet over kThinFallWay. Beer-Lambert alone left Gold Leaf's pond and a fall's strand with no colour at all, so
// a player could not tell water was there.
static const float kThinWaterWay = 150.0f;
static const float kThinFallWay = 600.0f;
float3 thin_water_tint(WaterMedium m, float way, float least) {
    return rt_water_hue(exp(-m.sigma_a * max(least - max(way, 0.0f), 0.0f)));
}
// A fall's white water's colour: light scattered among a strand's bubbles crosses some kFallWhitePaths strands of its
// water before it leaves (a strand's water, kFallStrand, a few times over: bubbles scatter, the water between them takes
// its colour), so a lagoon's white water is a little cyan (its red kept 0.69) and a clear river's all but white (0.85),
// by each body's own absorption, no tint of its own (owner 12-17: Beach Bowl's falls turquoise, Honeyhive's clear).
// Replaced (owner 12-17): over a fixed kFallWhitePaths strands Beach Bowl's warm sun came through its white water a
// salmon pink beside its turquoise, and the sheet's water, 18 to 35 units of a 12,000-unit clear way, took no colour
// at all: a grey veil.
//
// A fall's water is the water below it (owner 12-17: a frosted body read as jelly, not as the lagoon's or the stream's
// clear glossy water): a thin slab of that water, aerated, seen through, and white water in streaks.
//   white  aerated water (fall_aerated, kFallWhiteGreen: a dense froth, all but white, a trace of the water's colour,
//          never the light's), only where fall_water_of lays its streaks and the plunge.
static const float kFallWhiteGreen = 0.004f;
float3 fall_aerated(WaterMedium m, float green) {
    const float3 k = green * m.sigma_a / max(m.sigma_a.g, 1e-12f);
    const float3 y = sqrt(k / (1.0f + k));
    return rt_water_hue((1.0f - y) / (1.0f + y));
}
// The sheet's medium, by the stage's water kind, authored (water_plan.h fall_absorb, fall_scatter; g_fall), never read
// off its deep colour: its absorption green's g_fall.x a unit, the other colours by the kind's ratios at its hue's share
// (a grey loss at none), and its bubbles' scattering g_fall.y a unit, every colour alike.
float3 fall_sigma_a() {
    return g_fall.x * lerp(float3(1.0f, 1.0f, 1.0f), rt_water_ratio(), rt_water_hue_share());
}
// What `sheet` units of a fall's water pass of what lies behind (`seen`) and scatter toward the eye of the light about
// it (`light`): sigma_t = sigma_a + sigma_s, T = exp(-sigma_t d), L = T seen + (sigma_s / sigma_t)(1 - T) light. As the
// sheet thins to nothing it passes all and scatters none. Replaced (TO-PEER Batch A): a fixed 0.6 of green's 1/e for
// any sheet and kFallGlow 0.4 of the light in the deep water's colour over it, weighted by how much bluer than green that
// colour was: a thin lip took the colour of a thick plunge, and the liquid's own scatter (water_glow) came in twice.
// Never the colour the game paints the sheet in: a fall is clear water (the owner, 12-23).
float3 fall_sheet(float3 seen, float sheet, float3 light) {
    const float3 sigma_a = fall_sigma_a();
    const float sigma_s = max(g_fall.y, 0.0f);
    const float3 sigma_t = sigma_a + sigma_s;
    const float3 pass_ = exp(-sigma_t * max(sheet, 0.0f));
    const float3 albedo = sigma_s / max(sigma_t, 1e-9f);  // sigma_s is a part of sigma_t: at most 1
    return pass_ * seen + albedo * (1.0f - pass_) * light;
}
// The light about a fall's sheet at `at`, its face `n` toward the eye: the radiance cache's on each side (a cave's dark
// inside and the open air outside: by the open sky's on both, the sheet seen from behind a fall was lit as the open
// air, a flat grey wall), its far side's light passed through by kFallBackShare, the sun on its face and through it
// (kFoamThroughShare), and the lamps. `froth`: the light on its white water, a dense froth that scatters what reaches it
// from every side: half the sun at the least, the whole where it faces the sun, the brighter side's sky: never more than a
// white thing there takes (both sides' light whole, froth was brighter than any white thing; by their mean the Observatory's was duller than its stone).
static const float kFallBackShare = 0.5f;
// In a thing's shadow the sun still comes to white water by kFrothRoundShade, from the lit water and air about it, where the place is open to the
// sky (none in a cave). By its sky alone the Observatory's shaded fall was as dull as its clear water: no streak showed.
static const float kFrothRoundShade = 0.5f;
float3 fall_light(float3 at, float3 n, float3 sun_lit, float3 lamps, out float3 froth) {
#if RT_TRANSMIT_REFERENCE
    const float3 front = rt_sky_about(n), back = rt_sky_about(-n);
#else
    const float3 front = rt_sharc_find_smooth(at, n, rt_sky_about(n)), back = rt_sharc_find_smooth(at, -n, rt_sky_about(-n));
#endif
    const float facing = dot(n, rt_sun_about(n));
    const float3 weight = float3(0.2126f, 0.7152f, 0.0722f), sky = max(max(front, back), 0.0f);
    const float3 round_ = max(g_sun_light.rgb, 0.0f) * (kFrothRoundShade * saturate(dot(sky, weight) / max(dot(max(g_sky_light.rgb, 0.0f), weight), 1e-4f)));
    froth = max(sun_lit, round_) * (0.5f + 0.5f * max(facing, 0.0f)) + sky + lamps;
    return sun_lit * (max(facing, 0.0f) + kFoamThroughShare * max(-facing, 0.0f)) + max(front, 0.0f) + kFallBackShare * max(back, 0.0f) + lamps;
}
// Water racing down a slide's track is full of air: kSlideAir of what one sees of it is that white water, seen through the water about it, in the
// light cyan the game gives the track (the middle of Loopdeeswoop's drop, 102 227 255), the rest the look through. It is lit, never its own lamp:
// by the sun from every side as a fall's froth is (fall_light) and the brighter side's sky, gathered by the track's own waves (`net`) as over a floor
// kSlideNet down: the ripples show in it as small light and dark flecks. Clear alone, it was as dark as whatever sky stood under it.
static const float kSlideAir = 0.5f, kSlideNet = 120.0f;
static const float3 kSlideBody = float3(0.10f, 0.80f, 0.95f);
float3 slide_water(float3 through, float3 n, float3 sun_v, float net) {
    const float3 sun = max(g_sun_light.rgb, 0.0f) * (max(sun_v, kFrothRoundShade) * (0.5f + 0.5f * max(dot(n, rt_sun_about(n)), 0.0f)));
    const float3 sky = max(max(rt_sky_about(n), rt_sky_about(-n)), 0.0f);
    return lerp(through, kSlideBody * (sun + sky) * net, kSlideAir);
}
static const float kFallFootShare = 0.25f, kFallFootFade = 2.0f;  // a fall's foot (transmit_pixel): its share of the drop, its sheets
// The sheet's last kFallFootTaper of its impact (rt_waves.hlsli kFallImpactShare) thins to nothing at its foot, the
// receiving water's surface (water_pak.cpp rt_fall_meets_water): what runs on under the water is none of the fall's.
// Whole to its foot and past it, the sheet stood at full cover where the pool's surface met it (owner 12-18).
static const float kFallFootTaper = 0.1f;  // 60 units at Honeyhive: a feather at the waterline, no gap above it
// What is drawn under a fall's foot lies across its way down: its face within acos 0.5 (60 degrees) of level, whole by acos 0.8.
static const float kFallFootFloorFrom = 0.5f, kFallFootFloorWhole = 0.8f;
// The light the water itself sends toward the eye along `way` units of the view `dir` (into the water, the surface's
// normal `n` toward the eye): the refracted sun scattered once by Henyey-Greenstein's lobe (single_scatter, its way
// down lengthening with depth), and the sky's and the sun's light the water sends back, kWaterDeepBody of it where it
// is deep (water_light: rt_water_scattered's calibrated deep colour). `sun_v` the sun's visibility at the surface.
// That light comes in from above all along the way, not through the face looked through: by the stage's up, as
// rt_water_scattered takes it. By the face's own normal a ring's side wall and its far rim, seen along the water, had
// the sky's light alone and drew a nearly black band. The face's own shadow counts as far as the face lies level.
// A low sun, or one that stands beside a ball of water, still lights a body of water by kSunInWaterLeast of it: what goes in through a wave's face.
static const float kSunInWaterLeast = 0.5f;
static const float kWaterSideFrom = 0.3f, kWaterSideLevel = 0.8f;  // a face's height (n.up): a side wall, level water
float3 water_glow(WaterMedium m, float3 dir, float3 n, float way, float3 sun_v, float sunlit) {
    const float3 toward = water_sun_toward(n, m.ior);
    const float3 sun = max(g_sun_light.rgb, 0.0f) * sun_v * sunlit;  // the key's light where no sun is traced (sun_v 1)
    const float3 sun_in = dot(toward, toward) > 0.0f ? sun : float3(0.0f, 0.0f, 0.0f);
    const float level = dot(g_up.xyz, g_up.xyz) > 0.25f ? smoothstep(kWaterSideFrom, kWaterSideLevel, dot(n, normalize(g_up.xyz))) : 1.0f;
    // How much light wanders in it, not its colour: the water gives that light its own (rt_water_body). A warm sun's turned the cyan to a dull green.
    const float3 about = max(g_sky_light.rgb, 0.0f) + max(g_sun_light.rgb, 0.0f) * lerp(float3(1.0f, 1.0f, 1.0f), sun_v, level) * (sunlit * max(rt_sun_into_water(), kSunInWaterLeast));
    const float3 diffuse = dot(about, float3(0.2126f, 0.7152f, 0.0722f)).xxx;
    return water_light(m.sigma_a, m.sigma_s, m.g, dot(toward, dir), sun_in, saturate(-dot(dir, n)), saturate(dot(toward, n)),
                       diffuse, rt_water_body(), way);
}
// How much more of the sun a wave's face takes in than its body's still water (kWaveSunlit), whose shape is `shape` where no ring takes it.
// The light that goes round inside a body comes in from above (water_glow): on the side of a ball or a ring of water a wave turned up takes in
// more of it by as much as its cosine to the stage's up is more than the still face's (kWaveSideLeast at the least), kWaveSide of that: such a
// side mirrors a dark sky and shows nothing else of its waves. By the sun alone a ball of water it stands straight over, or every way about,
// sent the same light back from every wave. Level water has no such side.
static const float kWaveSide = 4.5f, kWaveSideLeast = 0.5f;
float wave_sunlit(uint at, float3 place, float3 n, float3 shape) {
    const uint ring = rt_item_ring(at);
    const float3 still = ring != 0u ? rt_ring_normal(ring, place) : shape, sun = rt_sun_about(still);
    const float3 up = dot(g_up.xyz, g_up.xyz) > 0.25f ? normalize(g_up.xyz) : still;
    const float level = dot(up, still);
    return clamp(1.0f + dot(n - still, kWaveSunlit * sun + (up - still * level) * (kWaveSide / max(level, kWaveSideLeast))), 0.5f, 1.6f);
}
// What a fall's water sends toward the eye at a point, its share `white` white water (lit as froth), the rest clear
// water: its surface's Fresnel share `mirror` goes to the mirror rt_clear.hlsl lays over it (that share's light is the
// mirror's, never also the sheet's), the rest passes into the sheet (fall_sheet). With the air between its strands
// (the caller's lerp by fall_w.water) that is L = (1 - W) L_gap + W Q L_foam + W (1 - Q)[F L_mirror + (1 - F)(T L_behind
// + L_scatter)]: rt_clear.hlsl adds W (1 - Q) F L_mirror and takes nothing more from T (by taking its Fresnel share of
// the whole of T it dimmed the air gaps and the white water twice, the clear water twice over: TO-PEER Batch A).
float3 fall_water_light(WaterMedium m, float3 seen, float sheet, float3 light, float3 froth, float white, float mirror) {
    seen *= thin_water_tint(m, sheet, kThinFallWay);
    const float3 water_ = (1.0f - mirror) * fall_sheet(seen, sheet, light);
    return lerp(water_, fall_aerated(m, kFallWhiteGreen) * froth, white);
}
// What stands behind a sheet at `at`. Where a river runs over its lip with no bed under it, a look goes under the river into the hollow
// and, lower, meets the rock: an edge right across the sheet (Beach Bowl). There the river's white water (kFallRiver of `froth`) stands in
// place of what is `seen`. It thins out by the way fallen (`air`, kFallRiverThins to kFallRiverGone), so the rock shows through the lower
// half. One place is asked for a whole strand, under the lip and behind it, whether the river lies over it.
static const float kFallRiver = 0.4f, kFallRiverThins = 0.6f, kFallRiverGone = 0.9f, kFallRiverWay = 300.0f, kFallRiverUnder = 200.0f;
float3 fall_river(float3 at, float3 look, FallPlace f, float3 seen, float3 froth, float air) {
    const float3 up = rt_eye_dir(-f.down), out_ = rt_eye_dir(f.out_);
    const float3 from = at + up * (f.at.z - kFallRiverUnder) + out_ * ((dot(out_, look) < 0.0f ? -kFallRiverWay : kFallRiverWay) - f.at.y);
    uint item, triangle_;
    float2 where_;
    float rise;
    [branch] if (f.drop > 0.0f && rt_closest(from, up, 2.0f * kFallRiverUnder, kMaskSeen | kMaskBlended, item, triangle_, where_, rise) &&
                 abs(rt_clear_ior(g_at.x + item * kItemBytes) - kRtWaterIor) < 0.015f) {
        seen = lerp(kFallRiver * froth, seen, smoothstep(kFallRiverThins, kFallRiverGone, air));
    }
    return seen;
}

// `fill`: the least light around the thing met (0: none). A bed under water stands in the water's own scattered light, which
// reaches it from every side (the light under the sea is diffuse: what the water scatters back toward the eye it scatters
// toward the bed as well); the open sky's mean, a dry surface's, holds none of it. Without it a steep face under water that the sun leaves (Beach Bowl's island skirt
// where it drops to the sea floor) took the sky's dim blue alone and drew a dark ribbon along the shore.
// `screen`: a thing met through glass, which the screen may show (the last hit of the walk, not a bed under water: the
// screen's pixel there is the water's): it takes the light the frame before's picture had on it, as a mirror's hit does (rt_reflect.hlsl); else the
// radiance cache's. With the cache alone the cabin behind Phantom's Starshroom porthole was lit as the open air around the
// ship, 1.37 of the converged path tracer's light and Toad in it 2.53 (RTAAA-032); with the screen's I, 1.02 and 1.09.
// The screen's light holds its lamps: none of the world grid's is added to it (`lit`). Both together gave half again the path tracer's
// light there (Rosalina's floor ring under her bubble, 51 against 34; the Good Egg capsule's inner room, 1.20 of it).
#if !RT_TRANSMIT_REFERENCE
// What a thing met through the layer takes of the light around it: the screen's where the frame before showed it (`screen`,
// rt_screen_cache_before), else the radiance cache's where it holds that place (an exit's floor, the bed, the room behind the glass), else the open
// sky's mean. `lit`: the lamps' light on it is in that.
// The screen's light is held to the denoiser's short memory of it, or a lamp put out goes on shining through the water for half a second. A frame
// late, it leaves the clear layer nothing to wait for: its passes run beside the lamps', the bounce's and the denoiser's.
// `cell` (Medium, in glass: rt_clear_from_cell): one cell of the cache, drawn by the pixel's even noise as often as it weighs, for all its light: `held`
// where its sun and lamps are known too, `direct` (rt_hit_direct_known), and no ray is cast for them. The layer's filter over time means the draws.
float3 transmit_light(RtHit h, bool screen, bool cell, uint2 pixel, inout uint seed, out bool lit, out bool held, out float3 direct) {
    lit = held = false;
    direct = float3(0.0f, 0.0f, 0.0f);
    if (rt_gem_solid(g_at.x + h.item * kItemBytes)) {
        return rt_sky_about(h.ns);  // one even light: the cache's small cells, seldom filled about a small stone, lay on it as grain
    }
    float3 seen;
    if (screen && (g_pass.z & 1u) != 0u && rt_screen_cache_before(g_guide_before, g_seen_before, h, seen)) {
        lit = true;
        return seen;
    }
    [branch] if (cell) {
        const float3 o = rt_sharc_find_drawn(h.at, h.ns, rt_sky_about(h.ns), rt_sample3(pixel, g_more.y, kSampleBedCell), seed);
        held = rt_hit_direct_known(h, direct);
        s_rt_sun_seen = float4(0.0f, 0.0f, 0.0f, 0.0f);  // (this hit's alone)
        return o;
    }
    return rt_sharc_find_smooth(h.at, h.ns, rt_sky_about(h.ns));
}
#endif
float3 transmit_shade(TransmitLook k, float3 fill, bool screen, inout uint seed) {
#if RT_TRANSMIT_REFERENCE
    // The mean of the walk's paths: its light traced on, mirrors traced on (rt_reference_paths.hlsli).
    const uint paths = max(uint(g_pass_value[0].x), 1u);
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    for (uint p = 0u; p < paths; ++p) {
        sum += ref_path(k.from, k.dir, 0.0f, false, 1.0f, seed);
    }
    return sum / float(paths);
#else
    // What the thing met takes of the light around it: the screen's I where the screen shows it (`screen`), else the
    // radiance cache's where it holds that place (an exit's floor, the bed, the room behind the glass), else the open
    // sky's mean; the lamps on it the grid's.
    bool lit, held;  // (never here: `screen` is false for what a sheet or the sea from under it shows)
    float3 direct;
    float3 o = rt_sky_mean();
    if (k.l.hit) {
        o = transmit_light(k.l.h, screen, false, uint2(0u, 0u), seed, lit, held, direct);
    }
    return rt_look_shaded(k.l, kRtShadeSunRay | (rt_clear_lamp_rays(false) ? kRtShadeLightRay : 0u) | kRtShadeLightWhole, max(o, fill), seed);
#endif
}

// The sun's visibility at the pixel's surface.
float3 sun_on_surface(int2 px) {
#if RT_TRANSMIT_REFERENCE
    return rt_sun_soft(g_sun_seen, g_guide, px);
#else
    return g_sun_seen.Load(int3(px, 0)).rgb;
#endif
}

// The nearest face of instance `self` on the ray past `least` (blended, both sides), its distance; false where none (an
// open mesh). `exit_only`: a ray inside a body leaves by a face it meets from behind (its back, the face's winding as the
// draw's culling reads it): the neighbouring front faces of a bevelled ridge, met at once by a ray just inside, are
// passed. Taken for its exit, such a face gave a way inside of about 0 and the stone none of its own light: black comb
// stripes along every bevel (Space Junk's octagonal tube and its pull-star crystal, RTAAA-025).
// The sheets in a slab of ice (rt_ice.hlsli: cracks) that the walk's own ray passes on its way to the far wall, kept as it finds that
// wall: no ray of their own.
struct IceSheets {
    bool sought;
    uint n;
    uint item[kIceSheetsMost], triangle_[kIceSheetsMost];
    float far_[kIceSheetsMost];
};
static IceSheets g_sheets = (IceSheets)0;
bool ice_sheet(uint item) {
    const uint at = g_at.x + item * kItemBytes;
    return (g_items.Load(at + 44u) & 255u) == kClassGlass && ice_by_index(rt_clear_ior(at));
}
void ice_sheet_keep(uint item, uint triangle_, float far_) {
    uint k = g_sheets.n;
    if (k == kIceSheetsMost) {  // the farthest gives way
        k = 0u;
        [unroll] for (uint o = 1u; o < kIceSheetsMost; ++o) {
            k = g_sheets.far_[o] > g_sheets.far_[k] ? o : k;
        }
        if (g_sheets.far_[k] <= far_) {
            return;
        }
    } else {
        ++g_sheets.n;
    }
    g_sheets.item[k] = item;
    g_sheets.triangle_[k] = triangle_;
    g_sheets.far_[k] = far_;
}
// What they send back of the sky and what they let through, for a look along `dir` in ice under a skin of normal `skin`, as far as
// `reach`: nearest first.
float3 ice_sheets(float3 dir, float3 skin, float reach, float3 lit, out float passes) {
    float3 light = float3(0.0f, 0.0f, 0.0f);
    passes = 1.0f;
    float from_t = 0.0f;
    [loop] for (uint turn = 0u; turn < g_sheets.n; ++turn) {
        uint k = kIceSheetsMost;
        [unroll] for (uint o = 0u; o < kIceSheetsMost; ++o) {
            if (o < g_sheets.n && g_sheets.far_[o] > from_t && g_sheets.far_[o] < reach && (k == kIceSheetsMost || g_sheets.far_[o] < g_sheets.far_[min(k, kIceSheetsMost - 1u)])) {
                k = o;
            }
        }
        if (k == kIceSheetsMost) {
            break;
        }
        from_t = g_sheets.far_[k];
        const uint at = g_at.x + g_sheets.item[k] * kItemBytes;
        float3 place[3];
        if (!triangle_corners_eye(RT_WIDE(g_items, at), RT_WIDE(g_items, at + 16u), g_items.Load(at + 40u), g_sheets.triangle_[k], place)) {
            continue;
        }
        const float3 face = rt_safe_normalize(cross(place[1] - place[0], place[2] - place[0]), skin);
        const float share = ice_sheet_share(saturate(abs(dot(face, dir))));
        const float3 back = reflect(dir, face), leaves = refract(back, -skin, kIceIndex);
        const float3 toward = dot(back, skin) > 0.0f && dot(leaves, leaves) > 0.0f ? leaves : back;
        const float white = ice_sheet_lit(dot(face, rt_sun_about(skin)));
        light += passes * (share * rt_sky_picture(toward) + white * lit * kIceSheetHue) * ice_dye(kIceSheetDye * from_t);
        passes *= (1.0f - share) * (1.0f - white);
    }
    return light;
}
bool own_face(uint self, float3 from, float3 dir, float least, float reach, out uint triangle_, out float2 where_, out float far_,
              bool exit_only) {
    triangle_ = 0u;
    where_ = float2(0.0f, 0.0f);
    far_ = reach;
    if (!(reach > least)) {
        return false;
    }
    RayDesc ray;
    ray.Origin = from;
    ray.Direction = dir;
    ray.TMin = least;
    ray.TMax = reach;
    NEBULA_RAY_QUERY(RAY_FLAG_FORCE_NON_OPAQUE) query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE, kMaskBlended, ray);
    while (query.Proceed()) {
        const uint met = rt_hit_item(query.CandidateInstanceID());
        if (met == self) {
            if (!(exit_only && query.CandidateTriangleFrontFace())) {
                query.CommitNonOpaqueTriangleHit();
            }
        } else if (g_sheets.sought && ice_sheet(met)) {
            ice_sheet_keep(met, query.CandidatePrimitiveIndex(), query.CandidateTriangleRayT());
        }
    }
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
        return false;
    }
    triangle_ = rt_hit_triangle(query.CommittedInstanceIndex(), query.CommittedPrimitiveIndex());
    where_ = query.CommittedTriangleBarycentrics();
    far_ = query.CommittedRayT();
    return true;
}

// A face the walk meets, its shape alone: where (at), its shading normal facing the ray (ns, by rt_hit_read's law: the
// smooth normal where it goes with the face, else the face's own), its vertex colour (as rt_hit_read gives it) and its
// record's roughness. The walk reads nothing else of a face; a whole rt_hit_read inlines the material program's
// evaluator (about 60 kB of the pass: RTQA-051's cold compile).
struct TransmitFace {
    float3 at;
    float3 ns;
    float3 ng;
    float3 vertex;
    float roughness;
};
TransmitFace transmit_face(uint item, uint triangle_, float2 where_, float far_, float3 origin, float3 direction) {
    RtHit h;
    rt_hit_read_shape(item, triangle_, where_, far_, origin, direction, h);
    TransmitFace f;
    f.at = h.at;
    f.ns = h.ns;
    f.ng = h.ng;
    f.vertex = h.vertex;
    f.roughness = h.roughness;
    return f;
}

// The walks (one a pixel; crystal one a colour), as steps: each step at most one query of the pixel's own instance
// (own_face) and one look (transmit_look), then the walk's one shading of the look it ends on (transmit_shade). One
// textual call of each, so the pass holds one copy of each walk's ray queries (each call of a function that traces is
// inlined whole). kWalkSteps: the longest walk, a body's (kPanesHigh inside, then out).
static const uint kWayWater = 0u, kWayWalls = 1u, kWayBody = 2u;
// A gem's (crystal or glass with a body in its row) light scattered inside (gem_in_scatter): the sun wrapped about the
// face, kGemWrap of it held on the side turned away (light enters every facet and scatters through the stone), and
// forward through the stone toward the eye, kGemForward of it, sharpening as the eye looks into the sun
// (Henyey-Greenstein's forward lobe, its cube: g near 0.6); the stage's lamps (the light grid: coins, Mario's spin,
// Star Bits) and the light about the face: the radiance cache's where it holds it (a crystal in a cave takes the
// cave's light, each facet what it faces, not an open sky it cannot see), else the lighting sky's mean (a stone in
// deep space by its sky's glow, never black). Every
// gem, whatever its program sums: the game marks its crystals unlit (item word 1 without kItemLit) because it fakes
// their shading with a painted sphere map the tracer does not draw; taken whole as their light, Space Junk's
// octagonal tube read a flat matte teal with no facet lit apart from the next.
static const float kGemWrap = 0.28f, kGemForward = 0.55f;
// The light that comes into a cut stone from every side, in shade too, or over dark ground nothing shows its hue: kGemShine of what the
// stage lays on a white thing, half as much again through a facet that looks down and half as little through one that looks up: the light
// comes in from above and leaves the stone below, so its upper facets are clear and its lower ones hold its hue.
static const float kGemShine = 1.2f;
// What a cut stone holds stands in the light that comes into the stone, white as the light on its own body: at least this much of what the
// stage lays on a white thing. By the room's light alone a white mushroom in a crystal of the dark room was grey.
static const float kGemHeld = 1.0f;
// A clear stone's hue is its own over any ground: kGemOwnHue of what comes through takes the stone's hue at the brightness it has (by the
// filter alone gold behind a blue stone came through yellow-green, a white sky behind a green one blue-grey), and where it is dark behind,
// the light in the stone stands at its rims, kGemLeast of it (over a dark planet they were black; laid over whole facets it was frost).
// A clear crystal takes only kGemOwnClear of it, over every ground the same: with more, what stands behind one was a blue haze, and over
// lava it was a solid blue block. Its tint comes of the way through it, and its own light stands at its rims alone.
static const float kGemOwnHue = 0.45f, kGemOwnMost = 0.9f, kGemOwnClear = 0.05f, kGemLeast = 0.4f;
static const float kSilverPasses = 0.3f;  // what a silver stone lets through of the light behind it
static const float kGemDeep = 0.35f;
// A deep stone is looked into: the look bent in through its polished skin meets one of the large planes at its back, is sent back, and meets
// a second (StonePlane: the plane toward the look, its own share of the light, 0 to 1, and 1 on a line where it meets its neighbour). Each
// plane is one even pane of red by its share and by how it stands to the light, brighter where it sends the look back whole (kDeepTurns, the
// cosines about the critical angle), the second seen fainter through the first. So the planes stand dark and bright against each other, shift
// behind the skin and change as the stone rolls. The light that comes in at the highlight gathers across the stone from it (kDeepGather,
// cut by the planes); toward the skin's rim the stone is dark.
struct StonePlane {
    float3 n;
    float own;
    float edge;
};
static const float kDeepDark = 0.008f, kDeepFirst = 0.080f, kDeepSecond = 0.13f, kDeepGather = 1.1f, kDeepAcross = 0.35f;
static const float kDeepOpen = 0.7f;  // the share of the sun's light in it that no shadow on its skin takes: it comes in all about
static const float2 kDeepTurns = float2(0.72f, 0.97f);
float deep_light(float3 n, float3 look, float3 in_, StonePlane first, StonePlane second) {
    const float3 sun = rt_sun_about(n), up = dot(g_up.xyz, g_up.xyz) > 0.25f ? normalize(g_up.xyz) : sun;
    const float3 lamp = normalize(0.6f * up + 0.4f * sun);
    const float turned = 1.0f - smoothstep(kDeepTurns.x, kDeepTurns.y, dot(-in_, first.n));
    const float lit = kDeepFirst * lerp(0.06f, 1.0f, first.own * sqrt(first.own)) * lerp(0.4f, 1.6f, smoothstep(-0.75f, 0.75f, dot(first.n, lamp))) * lerp(0.6f, 1.7f, turned) +
                      kDeepSecond * second.own * second.own * second.own * lerp(0.3f, 1.6f, smoothstep(-0.6f, 0.8f, dot(second.n, lamp)));
    const float3 mid = normalize(sun - look), across = normalize(lerp(-look, 2.0f * dot(mid, look) * look - mid, kDeepAcross));
    const float near_ = saturate(dot(normalize(n + 0.2f * first.n), across));
    const float gathered = kDeepGather * (pow(near_, 140.0f) + 0.09f * pow(near_, 18.0f));
    const float rim = smoothstep(0.05f, 0.45f, -dot(n, look));
    return (kDeepDark + lit + 0.03f * first.edge + 0.02f * second.edge + gathered * (0.5f + 4.0f * lit)) * rim;
}
static const float kGemClearMost = 0.3f;  // the most body of a clear stone (rt_records.h kRtGemClear); a dyed one has more
// Each facet by where its look leaves the stone (`out_`): toward the light above it is bright, toward the ground dark. By the face alone
// every facet of one side was as bright as the next, and a crystal in a dark place stood as one even block (Star Festival's).
float gem_shine(float3 n, float3 out_) {
    const float3 above = dot(g_up.xyz, g_up.xyz) > 0.25f ? normalize(g_up.xyz) : float3(0.0f, 0.0f, 0.0f);
    const float up = dot(n, above);
    return kGemShine * (1.0f - 0.5f * up) * (0.4f + 1.6f * smoothstep(-0.3f, 0.8f, dot(out_, above))) * rt_lum(max(g_sun_light.rgb, 0.0f) + max(g_sky_light.rgb, 0.0f));
}
float3 gem_in_scatter(float3 at, float3 n, float3 look, float3 sun_v) {
    const float3 sun = max(g_sun_light.rgb, 0.0f) * sun_v;
    const float wrap = kGemWrap + (1.0f - kGemWrap) * saturate(dot(n, rt_sun_about(n)));
    const float forward = kGemForward * pow(saturate(dot(look, rt_sun_about(look))), 3.0f);
#if RT_TRANSMIT_REFERENCE
    const float3 about = rt_sky_mean();
#else
    const float3 about = max(rt_sharc_find_smooth(at, n, rt_sky_mean()), 0.0f);
#endif
    return sun * (wrap + forward) + rt_grid_light_whole(at, n, 0xFFFFFFFFu, rt_clear_lamp_rays(true)) + about;
}
static const uint kWalkSteps = kPanesHigh + 1u;
// A step's phases: the first (an own face and a look), the water's fallback (an own face alone), the last look alone.
// How far past the pixel's place, in its skins, the walk's first face is looked for (own_face's least): the place
// rebuilt from the depth or the guide's distance stands off the traced triangle by up to that.
static const float kOwnLeastSkins = 3.0f;
static const float kPaneBefore = 5.0f;  // skins before a pane its look starts: its place is off its flat face by up to that
static const uint kStepFirst = 0u, kStepSheet = 1u, kStepLast = 2u;

// A shelf's edge under water: the bed's look past it meets nothing (the floor the game draws there is not traced:
// Beach Bowl's pool beside its sand shelf). kShelfLooks looks from the surface's point,
// slanting down kShelfDip under the surface each way about it, find the shelf's sand within kShelfReach units; the
// nearest is the bed's place the look aims at, `off` its way from the point. A shelf's bed goes on down kShelfSlope
// units a unit from its edge to the drawn floor's own depth (the walk's shelf_way); the water there is never
// bottomless, a floor standing in the depth.
static const uint kShelfLooks = 8u;
static const float kShelfReach = 1600.0f, kShelfDip = 0.45f, kShelfSlope = 1.0f;
static const float kFloorFarthest = 65536.0f;  // a drawn floor's way under water past which the depth holds no floor
bool shelf_near(float3 at, float3 n, out float3 bed, out float off) {
    bed = float3(0.0f, 0.0f, 0.0f);
    off = kShelfReach;
    const float3 side = normalize(abs(n.y) < 0.9f ? cross(n, float3(0.0f, 1.0f, 0.0f)) : cross(n, float3(1.0f, 0.0f, 0.0f)));
    const float3 other = cross(n, side);
    bool met = false;
    [loop] for (uint k = 0u; k < kShelfLooks; ++k) {
        const float angle = float(k) * (6.283185307f / float(kShelfLooks));
        const float3 way = normalize(side * cos(angle) + other * sin(angle) - n * kShelfDip);
        uint item, triangle_;
        float2 where_;
        float far_;
        if (nearest_on_ray(at, way, off, kMaskOpaque | kMaskCutout, false, 0xFFFFFFFFu, item, triangle_, where_, far_) &&
            far_ < off) {
            off = far_;
            bed = at + way * far_;
            met = true;
        }
    }
    return met;
}

// The turn of the surface's normal from the pixel to its neighbours of the same item (the larger of the two axes'
// smaller turns): a ray cone's curvature term (Akenine-Moller et al. 2021) for a look the surface bends.
float normals_turn(int2 px, uint item, float3 smooth_) {
    uint w_, h_;
    g_out.GetDimensions(w_, h_);
    const int2 last = int2(w_ - 1u, h_ - 1u);
    float turn = 0.0f;
    [unroll] for (uint axis = 0u; axis < 2u; ++axis) {
        const int2 step_ = axis == 0u ? int2(1, 0) : int2(0, 1);
        float least = 2.0f;
        [unroll] for (int side = -1; side <= 1; side += 2) {
            const int2 q = clamp(px + step_ * side, int2(0, 0), last);
            if (any(q != px) && g_item_map.Load(int3(q, 0)).x == item) {
                least = min(least, length(rt_unoct(g_normals.Load(int3(q, 0)).rg) - smooth_));
            }
        }
        turn = max(turn, least < 2.0f ? least : 0.0f);
    }
    return turn;
}

// The nearest solid thing of the characters and moving parts (`moving`), or of everything else, on the ray between `least` and `reach`:
// its way, or -1.
float water_nearest(float3 from, float3 dir, float least, float reach, bool moving) {
    if (!(reach > least)) {
        return -1.0f;
    }
    RayDesc ray;
    ray.Origin = from;
    ray.Direction = dir;
    ray.TMin = least;
    ray.TMax = reach;
    NEBULA_RAY_QUERY(RAY_FLAG_FORCE_NON_OPAQUE) query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE, kMaskSeen, ray);
    while (query.Proceed()) {
        if (((g_items.Load(g_at.x + rt_hit_item(query.CandidateInstanceID()) * kItemBytes + 4u) & kItemMoves) != 0u) == moving) {
            query.CommitNonOpaqueTriangleHit();
        }
    }
    return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? query.CommittedRayT() : -1.0f;
}
// Water shows Mario, and whatever else moves, where he is (the owner, 12-23): the look at a pixel the game draws him in goes straight on to
// him, and a bent look that meets him goes on past him to what stands there. By Snell's law a swimmer was thrown to the rim of Good Egg's
// ball of water, and off the sunken floor he stands on at Beach Bowl, so the player steered a Mario who was not there.
// The drawn item's row rules a still one out without a ray; what moves must stand there for a ray too: Beach Bowl's sea has a sheet of its own
// that moves under the water, no look ever meets it, and the sea's floor behind it was gone in hard-edged patches.
bool water_shows_mover(float3 place, float3 look, float3 drawn, int2 px) {
    const uint item = g_drawn_items.Load(int3(px, 0)).x;
    if (item != 0u && (g_items.Load(g_at.x + (item - 1u) * kItemBytes + 4u) & kItemMoves) == 0u) {
        return false;
    }
    const float deep_in = length(drawn) - length(place), slack = max(0.005f * length(drawn), 2.0f);
    return dot(drawn, drawn) > 0.0f && deep_in > 0.0f && water_nearest(place, look, max(deep_in - slack, 0.0f), deep_in + slack, true) >= 0.0f;
}

// The still surface's normal at a pixel of water, toward the eye: with none of the waves over it.
float3 water_still(int2 px, uint at, float3 place, float3 look) {
    const uint ring = rt_item_ring(at);
    const float3 still = ring != 0u ? ring_still(ring, place) : rt_unoct(g_shape.Load(int3(px, 0)));
    return dot(still, look) < 0.0f ? still : -still;
}

// Down into the water at a pixel that sees it from under, by the body's own way out of it. By the look alone (water_still) an eye just under a
// sea's level that looks down into the hollow of a wave had it the other way round. Water with no ring has no other way to tell.
float3 water_down(int2 px, uint at, float3 place, float3 look) {
    const uint ring = rt_item_ring(at);
    return ring != 0u ? -rt_ring_normal(ring, place) : water_still(px, at, place, look);
}

// `dir` on the side of the still surface that `level` points to: turned back over it where it goes to the other.
float3 level_kept(float3 dir, float3 level) {
    const float down = dot(dir, level);
    return down < 0.0f ? dir - (2.0f * down) * level : dir;
}

// The face water bends the view of its bed by: the picture through the surface never folds. A look bent by a slope is thrown over the bed by
// `thrown` x the slope, so along the surface that throw changes by `thrown` x the waves' curvature; at 1 the bed folds over itself and what lies
// there is seen in scraps (Mario swimming at Sea Slide was red and blue rags). The waves shorter than kBendThrown x thrown x their slopes are left
// out of the bend, which holds the change under a half (water_tests.cpp test_bend_folds, by the sea's own spectrum); the mirror, the glint and the
// crests keep every wave. `thrown`: the look's own gain, d/d(slope) of its place on the bed over the depth, (1 - cos a / (ior cos t)) / cos2 t by
// Snell's law (0.25 straight down, 2.3 at a low look), by the depth, less what the eye's own way to the surface spreads its looks by.
static const float kBendThrown = 6.0f;
// The least depth the bend counts under a channel's water, and under water with no bed of its own to ask: what the pixel sees straight on may
// be Mario just under the surface, and by his depth alone the waves over him bent the look past him, over his very outline.
static const float kChannelDeep = 600.0f, kPoolDeep = 200.0f;
// How much a change of the bend's slope over the surface the ripples of a swimmer make at their steepest, a unit: they are left out as the waves are.
static const float kRippleBend = 0.04f;
float3 water_bend_face(int2 px, uint at, RtSurface s, float3 look, float3 n, float ior) {
    const uint words = sea_words();
    if (words == 0u) {
        return n;
    }
    const uint ring = rt_item_ring(at);
    // Under a slide's track there is no bed to fold, but the open sky: every wave the pixel draws bends the look. By the throw to what lies
    // behind it, without end, none was left, and Loopdeeswoop's drop was a clear pane with the sky's blue in hard blocks.
    if (ring_is_slide(ring)) {
        return n;
    }
    const float3 up = water_still(px, at, s.at, look);
    const float3 at_world = rt_wave_world(s.at);
    const float3 drawn = place_at(px);
    const float straight = dot(drawn, drawn) > 0.0f ? max(dot(s.at - drawn, up), 0.0f) : kDeepDepth;
    SeaWater w = sea_water(ring, g_items.Load(at + 60u), straight);
    float depth = max(straight, kPoolDeep), waves = w.waves;
    [branch] if (w.body != 0u) {
        const SeaBody b = g_items.Load<SeaBody>(w.body);
        const float3 d = at_world - b.origin;
        const float bed = sea_bed(b, float2(dot(d, b.side), dot(d, b.front)));
        waves = b.waves;
        depth = bed < kDeepDepth ? bed : max(straight, kChannelDeep);
    }
    depth = clamp(depth, 0.0f, rt_water_clear());
    const float ca = saturate(-dot(look, up)), ct = sqrt(1.0f - (1.0f - ca * ca) / (ior * ior));
    const float gain = (1.0f - ca / (ior * ct)) / (ct * ct);
    const float3 share = sea_share(waves, depth);
    const float thrown = gain * depth / (1.0f + depth * ca * ca / (ior * ct * ct * ct * max(length(s.at), 1.0f)));
    const float width = kBendThrown * thrown * sqrt(kSeaSteep * dot(share * share, sea_whole(words)));
    if (width <= -s.at.z * sea_drawn_angle()) {
        return n;
    }
    float variance;
    g_sea_smooth = true;
    g_sea_ripples_kept = 1.0f / (1.0f + kRippleBend * thrown);
    float3 rise = sea_rise(w, at_world, rt_world_dir(up), float3(0.0f, 0.0f, 0.0f), width / kSeaFootprint, 1.0f, variance);
    g_sea_ripples_kept = 1.0f;
    g_sea_smooth = false;
    rise = ring != 0u ? rise + sea_swell(w, ring, at_world) : rise * sea_kept(waves, depth);
    const float3 face = water_tilted(up, rise);
    return dot(face, look) < 0.0f ? face : up;
}

// The face the surface seen from under water turns a look by, by the same rule: a look is turned by `turn` of the slope (its mirror by twice it, the
// window out by the water's index less 1, kWindowBend of it), over the cosine it meets the surface at, and what it shows may stand any way off, so what is thrown is by
// the eye's own way to the surface.
// Three faces at once, by one reading of the sea (audit S4): `turns` the mirror's, the window's and the sun's.
void water_under_faces(int2 px, uint at, float3 place, float3 look, float3 turns, out float3 faces[3], out float3 hidden) {
    hidden = float3(0.0f, 0.0f, 0.0f);
    const uint words = sea_words(), ring = rt_item_ring(at);
    const float3 up = water_still(px, at, place, look);
    faces[0] = up;
    faces[1] = up;
    faces[2] = up;
    if (words == 0u) {
        return;
    }
    const float3 at_world = rt_wave_world(place);
    SeaWater w = sea_water(ring, g_items.Load(at + 60u), kDeepDepth);
    const float waves = w.body != 0u ? asfloat(g_items.Load(w.body + 28u)) : w.waves;
    const float3 share = sea_share(waves, kDeepDepth);
    const float3 thrown = turns * length(place) / max(-dot(look, up), kUnderLow);
    const float3 width = max(kBendThrown * thrown * sqrt(kSeaSteep * dot(share * share, sea_whole(words))), -place.z * sea_drawn_angle());
    const float3 kept = 1.0f / (1.0f + kRippleBend * thrown);
    float3 rises[3];
    g_sea_smooth = true;
    sea_rise_three(w, at_world, rt_world_dir(up), width / kSeaFootprint, kept, rises, hidden);
    g_sea_smooth = false;
    float3 swell = float3(0.0f, 0.0f, 0.0f);
    float share_kept = 1.0f;
    if (ring != 0u) {
        swell = sea_swell(w, ring, at_world);
    } else {
        share_kept = sea_kept(w.waves, kDeepDepth);
    }
    [unroll] for (uint k = 0u; k < 3u; ++k) {
        const float3 face = water_tilted(up, rises[k] * share_kept + swell);
        faces[k] = dot(face, look) < 0.0f ? face : up;
    }
}

// One pixel of the clear layer: this frame's of the checkerboard, or (`lone`) one it left out that no traced pixel of
// its surface stands beside (rt_checker_lone), which the census does not count again (its traced partner stands for it).
// Which of the clear layer's pixels this build draws (RTQA-051): 0 every one (the reference, made at its first use);
// 1 water seen from over it, and T cleared where nothing refracts (transmit); 2 water seen from under it (transmit_under); 3 glass,
// crystals and bubbles (transmit_glass); 4 falls (transmit_fall). The walk dispatches 2 to 4 after 1, each on the frames that can hold
// its pixels, so each pixel is written by one of them. The branch a build leaves out is cut from its text, not skipped at run time: one build of both
// paths was a 1.05 MB DXIL (1.96 MB SPIR-V) that a cold driver cache compiled 61 s (Direct3D 12) and 80 s (Vulkan)
// before the tracer could start.
#ifndef RT_TRANSMIT_PIXELS
#if RT_TRANSMIT_REFERENCE
#define RT_TRANSMIT_PIXELS 0
#else
#define RT_TRANSMIT_PIXELS 1
#endif
#endif
// The class a build meets, told as a constant, so a compiler leaves the others' paths out: with the class read as a word of the
// item, every water pixel's program held the crystals' walk too, and Freezeflame's ice took 3.5 times as long.
#if RT_TRANSMIT_PIXELS != 0
static const uint kBuildClass = RT_TRANSMIT_PIXELS == 3 ? kClassGlass : RT_TRANSMIT_PIXELS == 4 ? kClassWaterFoam : kClassWater;
#endif
static const uint kBuildTiles = RT_TRANSMIT_PIXELS == 0 ? kTilesAny : RT_TRANSMIT_PIXELS == 3 ? kTilesGlass : RT_TRANSMIT_PIXELS == 4 ? kTilesFall : kTilesWater;
static const bool kMeetsGlass = RT_TRANSMIT_PIXELS == 0 || RT_TRANSMIT_PIXELS == 3;
// Whether this build traces a pixel, asked before anything is: its clear surface is of the build's class. (One exit: each early return of an
// inlined function is another OpSwitch in its SPIR-V.)
bool transmit_takes(uint3 id) {
    uint width, height;
    g_out.GetDimensions(width, height);
    bool takes = false;
    if (id.x < width && id.y < height) {
#if RT_TRANSMIT_REFERENCE
        g_t_mean[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);  // no T here: no sums (a traced pixel writes its own)
#endif
        const int3 here = int3(id.xy, 0);
        const uint item = g_item_map.Load(here).x;
        if (g_guide.Load(here).a != 0.0f && item != 0u) {
            const uint klass = g_items.Load(g_at.x + (item - 1u) * kItemBytes + 44u) & 255u;
#if RT_TRANSMIT_PIXELS == 0
            takes = klass == kClassWater || klass == kClassWaterFoam || klass == kClassGlass;
#else
            takes = klass == kBuildClass;
#if RT_TRANSMIT_PIXELS == 1 || RT_TRANSMIT_PIXELS == 2
            // On a frame of halves both builds of the water run, each for the looks of its own side.
            [branch] if (takes && rt_eye_halves()) {
                takes = rt_clear_under(int2(id.xy)) == (RT_TRANSMIT_PIXELS == 2);
            }
#endif
#endif
        }
    }
    return takes;
}

// A pixel transmit_takes.
void transmit_pixel(uint3 id, bool lone) {
    const int3 here = int3(id.xy, 0);
    const float4 guide = g_guide.Load(here);
    const uint item = g_item_map.Load(here).x;
    const uint at = g_at.x + (item - 1u) * kItemBytes;
#if RT_TRANSMIT_PIXELS == 0
    const uint klass = g_items.Load(at + 44u) & 255u;
#else
    const uint klass = kBuildClass;
#endif
    const bool foam = klass == kClassWaterFoam;
    const bool water = klass == kClassWater;
    const float thickness = max(rt_finite(asfloat(g_items.Load(at + 68u))), 0.0f);  // a record's word: finite, never under 0
    rt_eye_side_clear(int2(id.xy));
    const bool from_under = water && rt_eye_under();
    rt_shade_begin(g_pass.w);
#if RT_TRANSMIT_PIXELS == 0 || RT_TRANSMIT_PIXELS == 2
    if (from_under) {
        // The camera under water: the surface seen from inside. Water to air at 1.333: inside the critical cone
        // (48.6 degrees from the normal: Snell's window) the ray leaves into the air and sees the sky, the sun's
        // land and what stands over the water, squeezed into the window; outside it the surface is a perfect mirror
        // (total internal reflection) of the bed and its caustics, under the same waves. The way from the eye to the
        // surface is the programs' (the same clear way, rt_water_clear); T is what comes to the surface's underside
        // toward the eye: from the air as it is, from the bed by the way back down to it.
        const RtSurface u = rt_surface(int2(id.xy), guide, g_normals.Load(here), g_motion.Load(here).w);
        // The far side of the water behind what is drawn (Bonefin's ball past its core) is hidden by it, as the raster's
        // depth test hides it (kClearSlack, the same test as the surface from above): without it those sheets were
        // drawn over the bed, torn and dark where Snell's window opened on black space.
        const float3 before_it = place_at(int2(id.xy));
        if (dot(before_it, before_it) > 0.0f && -u.at.z > -before_it.z + max(kClearSlack * -before_it.z, 1.0f) * 1.001f) {
            g_out[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
            return;
        }
        const float3 eye_dir = normalize(u.at);
        // Toward the eye (down into the water): the window's face with the waves that ripple what it shows, the mirror's with the long ones alone
        // (water_under_faces). By every wave each pixel near the critical angle went to the sky or to the mirror on its own: hard dark and light
        // flecks. What the window's face leaves out is `hidden`, the variance of its slopes, and goes into the window's rim and the sun's picture.
        const uint water_ior_bits = g_items.Load(at + 60u) >> 12u & 255u;
        const float water_ior = water_ior_bits != 0u ? 1.0f + float(water_ior_bits) / 100.0f : 1.333f;
        float3 faces[3], faces_hidden;
        water_under_faces(int2(id.xy), at, u.at, eye_dir, float3(2.0f, kWindowBend * (water_ior - 1.0f), kUnderSunTurn), faces, faces_hidden);
        const float3 mirror_face = faces[0], un = faces[1];
        const float hidden = faces_hidden.y;
        const float c_in = saturate(-dot(eye_dir, un));
        const float c_out = sqrt(max(1.0f - water_ior * water_ior * (1.0f - c_in * c_in), 0.0f));
        // The slopes the face does not show, along the look: the look's cone takes them, magnified as refraction out of the water magnifies them
        // toward the window's rim; the rim is the Fresnel share averaged over the cosines they give (Bruneton and Neyret 2010, nine places of their
        // bell, kWindowSoft at least), so the window fades into the mirror as a real rippled surface does. The share is the exact dielectric
        // Fresnel from inside (water_optics.hlsli fresnel_dielectric, water to air): whole, total internal reflection, past the critical angle
        // (48.6 degrees at 1.333), never Schlick's approximation of it.
        const float tilt = sqrt(0.5f * max(hidden, 0.0f));
        const float under_cone = abs(g_ray.x) + min((water_ior - 1.0f) * tilt * water_ior * c_in / max(c_out, 0.1f),
                                                    kUnderTurnPixels * abs(g_ray.x));
        const float rim = min(kWindowSoft + sqrt(max(1.0f - c_in * c_in, 0.0f)) * tilt, kWindowSoftMost);
        float mirror_share = 0.0f, tap_sum = 0.0f;
        [unroll] for (int tap = -4; tap <= 4; ++tap) {
            const float weight = exp(-0.125f * float(tap * tap));
            mirror_share += weight * fresnel_dielectric(saturate(c_in + 0.5f * float(tap) * rim), water_ior, 1.0f);
            tap_sum += weight;
        }
        mirror_share /= tap_sum;
        // Out at the rim where the pixel's own cosine is past it: along the surface, the window's edge.
        const float3 out_bent = refract(eye_dir, un, water_ior);
        const float3 along = eye_dir - dot(eye_dir, un) * un;
        // Both looks keep to their side of the still surface, as the sea's mirror does from above (rt_clear.hlsl): one that a wave's slope turns
        // over it meets the next wave and is turned back.
        const float3 level = water_down(int2(id.xy), at, u.at, eye_dir);
        const float3 out_dir = level_kept(dot(out_bent, out_bent) > 0.0f ? out_bent
                                          : dot(along, along) > 1e-8f ? normalize(normalize(along) - 0.05f * un) : -un, -level);
        uint under_seed = rt_seed(id.xy, g_more.y, 53u);
        const float under_sun = (g_more.z & 1u) != 0u ? saturate(sun_on_surface(int2(id.xy)).g) : 1.0f;
        float3 under = float3(0.0f, 0.0f, 0.0f);
        // Out through the window the look leaves this body of water (g_water_left: its own sheet not met again); turned
        // back, it goes on in the water (g_look_under: its way to what it meets, the far side of the water's surface
        // from inside, the deep water's colour where it meets nothing). Toward the window's edge the surface mirrors
        // more and more of the water below (Fresnel's share from inside, whole at the critical angle), so near the edge
        // both are looked at, each by its share: by the one or the other the window's rim switched hard between the
        // bright sky and the dark mirror, a speckled ring under every wave (RT-AAA spec, Subsystem 4.2).
        // R1 (audit 03 §5.6, water_optics.hlsli decide_paths): each branch is traced where it carries kPathCut (5%) of
        // the pixel's expected light at least; under that it takes its prefiltered light (the window's: the sky along
        // its way out; the mirror's: the deep water's own light), never nothing. A branch neither estimate can see (a
        // dark sky over lit things) is traced.
        const bool window = mirror_share < 1.0f;
        const float3 window_pre = rt_sky_picture(out_dir);
        const float3 mirror_dir = level_kept(reflect(eye_dir, mirror_face), level);
        const float3 mirror_pre = rt_under_far(under_sun.xxx, mirror_dir);
        InterfacePaths paths;
        paths.fresnel = mirror_share;
        paths.transmittance = 1.0f;
        paths.reflect_prefiltered = luminance(mirror_pre);
        paths.refract_estimate = luminance(window_pre);
        const PathDecision cut = decide_paths(paths);
        const bool look_out = window && (cut.trace_refraction || !cut.trace_reflection);
        const bool look_back = mirror_share > 0.0f && (cut.trace_reflection || !cut.trace_refraction);
        under = (look_out || !window ? float3(0.0f, 0.0f, 0.0f) : (1.0f - mirror_share) * window_pre) +
                (look_back ? float3(0.0f, 0.0f, 0.0f) : mirror_share * mirror_pre);
        // The sun and the open sky by every wave that is drawn, not by the window's calm face: many small lights that run with the waves, where the
        // window's face drew one soft patch, and a sky bent wave by wave (it has no outline a wave could tear).
        const float3 sun_face = faces[2];
        const float sun_hidden = faces_hidden.z;
        const float3 sky_bent = refract(eye_dir, sun_face, water_ior);
        const uint looks = (look_out ? 1u : 0u) + (look_back ? 1u : 0u);
        [loop] for (uint w = 0u; w < looks; ++w) {
            const bool out_ = look_out && w == 0u;
            const float3 under_dir = out_ ? out_dir : mirror_dir;
            g_water_left = out_ ? item - 1u : 0xFFFFFFFFu;
            g_water_left_at = u.at;
            g_water_left_level = level;
            g_water_left_gap = kClearSheetGap + ring_swing(rt_item_ring(at));
            g_look_under = !out_;
            // A look back into a ball of water ends at its far side however near that is. A low one's far side lies within the gap of the level it
            // left and is no water it can meet: just under the face of Bonefin's ball it went on past the ball and took the light of endless
            // water, bright areas with a hard edge beside the dark ones of the looks a little steeper. To twice the gap, for the waves there.
            const float ball_way = out_ ? 0.0f : water_ball_way(rt_item_ring(at), u.at, under_dir);
            const bool low = ball_way > 0.0f && ball_way * dot(under_dir, level) < 2.0f * g_water_left_gap;
            const TransmitLook k = transmit_look(u.at + (out_ ? -un : un) * u.skin, under_dir, low ? max(ball_way, 1.0f) : kSeenReach, under_cone, low, low);
            const float far_ = k.met ? k.far_ : ball_way > 0.0f ? ball_way : 1e30f;
            g_water_left = 0xFFFFFFFFu;
            g_water_left_level = float3(0.0f, 0.0f, 0.0f);
            g_look_under = false;
            const float share = out_ ? 1.0f - mirror_share : mirror_share;
            float3 met = transmit_shade(k, out_ ? float3(0.0f, 0.0f, 0.0f) : under_fill(far_, under_sun.xxx), false, under_seed);
#if !RT_TRANSMIT_REFERENCE
            if (out_ && !k.l.hit && dot(sky_bent, sky_bent) > 0.0f) {
                met = k.l.added + k.l.tint * rt_sky_picture(sky_bent);
            }
#endif
            // What the underside mirrors is seen through its own way of water (rt_eye_medium), the deep past a swimmer's sight.
            const float sight = rt_under_sight(far_);
            under += share * (out_ ? met : met * sight + rt_under_far(under_sun.xxx, mirror_dir) * rt_under_sent(sight, mirror_dir));
        }
        // About the sun the water and the sky glow (kUnderGlowWide: how far a wave's slope still finds it): by it every wave is seen from below.
        under += (under_sun_seen(eye_dir, sun_face, water_ior, sun_hidden) + kUnderGlow * under_sun_seen(eye_dir, sun_face, water_ior, sun_hidden + kUnderGlowWide)) *
                 (g_sun_light.rgb * under_sun);
        rt_count_sum(52u, rt_is_finite(under) ? 0u : 1u);  // a light not finite, counted before rt_radiance hides it
        g_out[id.xy] = float4(rt_radiance(under, 64.0f), 1.0f);
        return;
    }
#endif
#if RT_TRANSMIT_PIXELS != 2
    const RtSurface s = rt_surface(int2(id.xy), guide, g_normals.Load(here), g_motion.Load(here).w);
    // Behind the drawn surface past the slack primary-vis-clear allows (half a percent of the depth, at least a unit, in
    // front of the eye: kClearSlack, the same test; a shore's sheet runs on under the sand's edge): hidden by it, as the
    // raster's depth test hides it, and the pixel is left to the opaque layer. A tighter test here than there named a
    // sheet the clear layer then showed nothing of.
    // Water at the shore's edge: whole wherever it stands in front of the drawn ground, its way under the surface to the
    // sand going to nothing there (the walk's shore: Beer-Lambert over a way of 0 is the sand itself, wet), so the
    // water thins into the sand by its optics; the share eases over kShoreEdge of the slack about the meeting alone (the
    // two depths' precision). By a share ramped over the whole slack the shallows faded out in a band of their own and
    // Beach Bowl's shore showed a clipped seam where the water's colour stopped (RT-AAA spec, Subsystem 4.1).
    float share = 1.0f;
    float fall_foot = 1.0f;  // a fall: its share over the frame where its foot meets what is drawn (below)
    FallPlace fp = (FallPlace)0;
    {
        const float3 drawn = place_at(int2(id.xy));
        const float drawn_z = -drawn.z;
        const float slack = max(kClearSlack * drawn_z, 1.0f);
        if (dot(drawn, drawn) > 0.0f && -s.at.z > drawn_z + slack * 1.001f) {
            g_out[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
            return;
        }
        if (water && dot(drawn, drawn) > 0.0f) {
            share = smoothstep(-kShoreEdge * slack, kShoreEdge * slack, drawn_z + s.at.z);
            if (share < 1.0f / 255.0f) {
                g_out[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
                return;
            }
        }
        // A fall's foot, where it plunges into the pool or meets the rock it falls on: faded in over kFallFootFade of
        // its sheet's thickness in front of what is drawn there, over the last kFallFootShare of its drop alone (the
        // sheet down a cliff stands near the rock all the way). Cut where it went behind, a hard line showed across its
        // foot, from the cave behind Beach Bowl's fall most. Faded over 6% of its drop (260 units at Honeyhive), the
        // sheet thinned to nothing wherever the bank behind it stood that near, along a straight line of the bank's
        // depth: the diagonal cut across Honeyhive's foot, where the Original draws the sheet whole (owner 12-18).
        // Only where what is drawn there lies across the fall's way down (the pool, the ground it falls on: its face by
        // the drawn depth's neighbours): a bank or a wall behind the sheet, however near, is no foot. By the depth's gap
        // alone Honeyhive's sheet was cut along a diagonal where its lower half stands before the grassy bank (fk-i7).
        const bool flecks = foam && (g_items.Load(at + 4u) & kItemAlphaTested) != 0u;  // a splash's (fall_flecks): it has no foot
        [branch] if (foam && !flecks) {  // the stage's falls gone through one by one: for a fall's own pixels, not for every sea's
            fp = fall_place(rt_wave_world(s.at));
            const float taper = kFallFootTaper * clamp(kFallImpactShare * fp.drop, kFallImpactLeast, kFallImpactMost);
            fall_foot = 1.0f - smoothstep(fp.drop - taper, fp.drop, fp.at.z);
            if (fall_foot < 1.0f / 255.0f) {
                g_out[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
                return;
            }
        }
        if (foam && !flecks && dot(drawn, drawn) > 0.0f) {
            const float near_foot = smoothstep((1.0f - kFallFootShare) * fp.drop, fp.drop, fp.at.z);
            const float fade = max(kFallFootFade * fp.thick, kShoreEdge * slack);
            const float3 right = place_at(int2(id.xy) + int2(1, 0)), below = place_at(int2(id.xy) + int2(0, 1));
            const float3 across_drawn = cross(right - drawn, below - drawn);
            const bool faced = dot(right, right) > 0.0f && dot(below, below) > 0.0f && dot(across_drawn, across_drawn) > 0.0f;
            const float lies_across = faced ? smoothstep(kFallFootFloorFrom, kFallFootFloorWhole,
                                                         abs(dot(normalize(rt_world_dir(across_drawn)), fp.down))) : 1.0f;
            fall_foot *= lerp(1.0f, smoothstep(-kShoreEdge * slack, fade, drawn_z + s.at.z), near_foot * lies_across);
            if (fall_foot < 1.0f / 255.0f) {
                g_out[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
                return;
            }
        }
    }
    const float3 look = normalize(s.at);
    // The index (item word 15: bits 12-19 as (ior - 1) x 100; 0: the class's own).
    const uint ior_bits = g_items.Load(at + 60u) >> 12u & 255u;
    const float ior = ior_bits != 0u ? 1.0f + float(ior_bits) / 100.0f : (water || foam ? kRtWaterIor : 1.5f);  // as rt_clear.hlsl's
    // Crystal (index 1.7 and over: rt_clear.hlsl kOpticCrystal) is cut: each facet one flat face, so the view through it
    // bends by the facet's own normal, one way across the facet and another across the next, as a cut gem's. By the
    // smooth normal the crystals bent the view as a lens, the Star Bits inside smeared across the faces.
    const bool crystal = kMeetsGlass && klass == kClassGlass && ior >= 1.7f;
    const bool dyed = crystal && (g_items.Load(at + 60u) & 255u) >= 240u;  // core::kRtGemDyed: it holds nothing
    // A solid body of glass of water's index (not a film: thicker than kThinGlass; not an air body or ice by its index):
    // water held in glass, a water globe (rt_clear.hlsl clear_mode reads it as glass), a lens of water.
    const bool water_body = kMeetsGlass && klass == kClassGlass && abs(ior - kRtWaterIor) < 0.015f && thickness >= kThinGlass;
    // A soap bubble's skin in air, as rt_clear.hlsl clear_mode tells it (kOpticFilm).
    const bool film = kMeetsGlass && klass == kClassGlass && !rt_eye_under() && !rt_clear_fall(at) &&
                      (ior < kRtAirMost ? (g_items.Load(at + 60u) & 255u) == 0u : abs(ior - kRtWaterIor) < 0.015f && thickness < kThinGlass);
    const bool deep_stone = dyed && rt_deep_stone(at);
    const float3 facet = dot(s.normal, look) < 0.0f ? s.normal : -s.normal;
    // A fall's sheet by its smooth shape (the vertices' normal, the guide's, toward the eye), never its facet: a curved
    // lip is a few coarse facets, and by each facet's own normal the strands, the ribs' bend and the way back out turned
    // at every edge, dark glassy slats under Beach Bowl's lip that showed the cliff and sky in shards (owner 12-17).
    // Whole (g_shape), not the guide's packed normal: its 1.5 degree steps turned the way out through the ribs in steps,
    // a staircase in the cliff edge seen through Beach Bowl's lip (12-17).
    const float3 shape = rt_unoct(g_shape.Load(here));
    const float3 shape_eye = dot(shape, look) < 0.0f ? shape : -shape;
    const float3 n_eye = crystal && !deep_stone ? facet : dot(s.smooth_, look) < 0.0f ? s.smooth_ : foam ? shape_eye : deep_stone ? facet : s.normal;
    float3 n = n_eye;
    // The filter's colour in linear light at its own thickness: its class's through-colour
    // (lerp(white, art, k), rt_common.hlsli), not the art's whole colour (transmit_filter: the configured tint where the
    // record gives one). Held off black: the body's absorption is -ln(colour) and the walls take colour's powers, so a
    // black texel or a record of 0 would make an infinite absorption and, times a way of 0, a NaN.
    // A body of air (an index under kRtAirMost: an air bubble, a film's inside) takes nothing: air is clear whatever
    // its art's colour (by the art's, Drip Drop's air bubble read a dark olive egg, RTAAA-020).
    const float3 colour = kMeetsGlass && klass == kClassGlass && ior < kRtAirMost && (rt_eye_under() || (g_items.Load(at + 60u) & 255u) == 0u)
                              ? float3(1.0f, 1.0f, 1.0f)
                          : !water && !foam ? transmit_filter(at, g_layer_base.Load(here), crystal)
                                            : max(rt_clear_through(at), 1e-4f);
    // The look's spread a pixel (a ray cone: the texture detail of what it meets): the pixel's own angle, and the
    // turn the surface's normal makes from it to its neighbour bent on by refraction, (1 - 1 / ior) of it (ray cones'
    // curvature term, Akenine-Moller et al. 2021, for a refracted ray). By the pixel's angle alone the bed under a
    // rippled sea, each pixel's look sent its own way by its wave, read its texture's finest detail at points far
    // apart: a grain over Beach Bowl's lagoon floor that moved with every wave.
    const float cone = abs(g_ray.x) + min((1.0f - 1.0f / ior) * normals_turn(int2(id.xy), item, s.smooth_), kConeTurnPixels * abs(g_ray.x));
    uint seed = rt_seed(id.xy, g_more.y, 47u);
    float3 t = float3(0.0f, 0.0f, 0.0f);
    // The sun's visibility at the surface for the water's own light (g_more.z bit 0: the sun traced; else all of it,
    // as the light pass takes a stage without one).
    const float3 sun_v = (g_more.z & 1u) != 0u ? saturate(sun_on_surface(int2(id.xy))) : float3(1.0f, 1.0f, 1.0f);
    float foam_passed = 1.0f;  // a fall: what of the frame behind it T leaves to the frame (rt_clear.hlsl): none, T is whole
    const uint self = item - 1u;
    // Water: under the surface (the eye's ray refracted, at cosine cos_t to the normal), from `above` (a ray
    // from under the surface starts inside shallow ground) and `below` (the skin under it, for the body's own faces,
    // which a solid ray does not meet: the water is blended): the bed (the nearest solid or cut-out thing) before the
    // body's own far face, else that face refracted out (turned back inside past the critical angle, then on as
    // reflected; the way inside after it is not counted) and on into the scene: onto nothing solid, deep water.
    // Neither met: an open sheet with nothing solid under it (a code-drawn sea over the void: OceanBowl is one grid, no
    // floor) is deep water too. A look in water never ends in the sky but by leaving through another face of the water.
    // `way`: the way under water, from the surface (`deep`: no end).
    // Walls (clear glass, which the cook makes a shell; thin crystal or ice):
    // straight on from the lit side; each wall crossed takes sqrt(colour) ^ (1 / cos_t) (its own thickness over the
    // refracted slant); the far wall (the instance's next face; none on an open pane) also 1 - F; a solid inside before
    // it is seen (the planet in a bubble, the building in a capsule: W1).
    // A body: refracted in at `ior`, the instance's next face met inside (none: open, as if it left where it is); a
    // solid thing inside before it is what is seen (a planet in a glass ball, the building in Good Egg's capsule: W1);
    // else refracted out there, or turned back inside by total internal reflection (off the face, inside: the next
    // segment does not meet it again), at most the walk's panes (kPanesLow, kPanesHigh); then on into the scene. Crystal (index
    // 1.7 and over): a walk a colour at ior - 0.02, ior, ior + 0.02.
    // A crystal (RT-AAA spec, Optical Mode 1) and an air bubble in water (Optical Mode 3: water to air, 1 / 1.333) are
    // bodies whatever their record's thickness: the stone's facets bend and turn the light inside, the bubble is a
    // diverging lens of air (its middle refracted away from the normal into the air and back out, its rim past 48.6
    // degrees turned back whole: rt_clear.hlsl's mirror there).
    const bool air_bubble = kMeetsGlass && klass == kClassGlass && ior < kRtAirMost && rt_eye_under();
    // Ice: its own absorption by the units of its way, its bubbles' light over it (rt_ice.hlsli).
    const bool ice = kMeetsGlass && klass == kClassGlass && ice_by_index(ior);
    // A gem (crystal, or glass with a body in its row; not water's index, not ice's, not air) and an open one: a sheet,
    // its row's thickness under kThinGlass (rt_census.rs OPEN_GEM: a single-walled mesh, Space Junk's octagonal tube,
    // no closed solid to walk). Each wall it crosses is one traverse of the stone (wall_way), so its colour and its own
    // light come by the slant alone: thin straight on, deep along a grazing bevel.
    const bool gem = kMeetsGlass && klass == kClassGlass && !water_body && ior >= kRtAirMost && !ice;
    const bool gem_sheet = gem && thickness < kThinGlass && rt_optics(at).body > 0.0f;
    const uint way_kind = water ? kWayWater : foam || !kMeetsGlass ? kWayWalls : crystal || air_bubble || gem_sheet || thickness >= kThinGlass ? kWayBody : kWayWalls;
    // The eye under water: a glass or a bubble stands in the water, so its looks out (not the one inside a body, which
    // is its own air or glass) go on through water (rt_shade.hlsli g_look_under): what they meet seen through its way,
    // the sea's surface from inside, the deep water's colour where they meet nothing.
    const bool under_glass = kMeetsGlass && rt_eye_under() && !water && !foam;
    g_past_copy = water && (g_items.Load(at + 92u) & kRtOpticsSea) != 0u;
    // Aerated water (a fall's veil, foam): the art's tint none, water's medium over kFoamVeil instead.
    const bool fall = foam || (way_kind == kWayWalls && rt_clear_fall(at));
    // A fall's water, white water and air at the pixel (rt_waves.hlsli fall_water_at): one for every look (they differ
    // by their bend alone), made once, outside the looks' loop, where its strand noise is not laid out again per look.
    FallWater fall_w = (FallWater)0;
    [branch] if (fall) {
        [branch] if (foam && (g_items.Load(at + 4u) & kItemAlphaTested) != 0u) {
            fall_w = fall_flecks();
        } else {
            fall_w = fall_water_at(rt_wave_world(s.at), rt_world_dir(shape_eye), -s.at.z * abs(g_ray.x), saturate(-dot(shape_eye, look)));
        }
    }
    const uint colours = crystal && !deep_stone ? 3u : 1u;  // (a deep stone lets one colour through)
    // A fall's sheet: kFallLooks looks, by its normal a quarter pixel to either side across the screen (the neighbour's
    // own normal, of the same sheet, a quarter of the way), their mean T. One look bent by its pixel's rib alone switched
    // whole between the dark behind the fall and the sky past it where a crest bent it far enough: one- and two-pixel
    // streaks of sky over Honeyhive's fall that crawled as its ribs ran down.
    float3 fall_sum = float3(0.0f, 0.0f, 0.0f);
    float3 fall_side[2] = {n_eye, n_eye};
    if (foam) {
        uint w_, h_;
        g_out.GetDimensions(w_, h_);
        [unroll] for (uint k = 0u; k < 2u; ++k) {
            const int2 q = clamp(int2(id.xy) + int2(k == 0u ? -1 : 1, 0), int2(0, 0), int2(w_ - 1u, h_ - 1u));
            if (g_item_map.Load(int3(q, 0)).x == item) {
                const float3 side = rt_unoct(g_normals.Load(int3(q, 0)).rg);
                if (dot(side, look) < 0.0f) {
                    fall_side[k] = normalize(3.0f * n_eye + side);
                }
            }
        }
    }
    const uint looks = foam ? kFallLooks : colours;
    [loop] for (uint c = 0u; c < looks; ++c) {
        n = foam ? fall_side[c] : n_eye;
        // Glass bends by its index against the medium about it (rt_ior_seen); water by its own; a body of air met from
        // air (a bubble's skin: rt_clear.hlsl clear_mode's film) not at all.
        const float seen_ior = water || foam ? ior
                               : water_body && !rt_eye_under()          ? kGlobeIor
                               : ior < kRtAirMost && !rt_eye_under()    ? 1.0f
                                                                        : rt_ior_seen(ior);
        const float c_ior = colours == 3u ? seen_ior + kCrystalSpread * (float(c) - 1.0f) : seen_ior;
        float3 from = rt_ray_origin(s, look), dir = look;  // walls: straight on
        float3 out_normal = n;  // a body: the last face's normal toward the outside
        float inside = 0.0f;    // a body: the way inside
        float chord = 0.0f;     // a body: its first chord inside (a crystal's colour over it where the record gives no thickness)
        bool trapped = false;   // a body: its last turn inside was total internal reflection (no way out was left)
        float before = 1.0f;    // a crystal: the share of its way that lies before the thing it holds, kGemBefore where the look met one
        // A crystal: its placement's hue, the vertex colour of the first face met inside (the Star Bit boxes' emerald in
        // Gusty Garden, teal in Melty Molten), at its brightest channel whole: a grey vertex colour (a cage's) is white.
        float3 placement = float3(1.0f, 1.0f, 1.0f);
        bool placed = false;
        uint segment = 0u;
        float3 above = float3(0.0f, 0.0f, 0.0f), below = above;
        float to_surface = 0.0f;
        float way = 0.0f;  // water: the way under it
        float bed_down = 0.0f;  // water: how far under its still surface the bed met lies
        float pool = 0.0f;       // water: the share of a pool laid a few units over its floor (painted_pool)
        bool still = false;      // water seen from the air: a still pool's (still_pool)
        float net_whole = 1.0f;  // its waves' net of light on the bed, whole (bed_caustic)
        float shelf_way = 0.0f;  // water past a shelf's edge: the way down from it (shelf_near)
        bool straight = false;   // water: the look goes straight on, to something that moves (water_shows_mover)
        float3 face = float3(1.0f, 1.0f, 1.0f), factor = face;  // walls: half the body a face, what the walls take
        float3 inner_glint = float3(0.0f, 0.0f, 0.0f);          // walls: the sun off the far wall's inside, seen through
        if (way_kind == kWayWater) {
            // Into water from air: refract never turns back, and the refracted ray's cosine is at least
            // sqrt(1 - 1/ior^2).
            // Snell's law at the surface's own face, its waves and its round shape alike: a ball of water is a strong lens,
            // a bed stands nearer than it is, and the way under it is the bent one (straight on, a low look took its
            // colour over up to 3.9 times the way). The face is without the waves that would tear the bed apart (water_bend_face).
            straight = !rt_eye_under() && water_shows_mover(s.at, look, place_at(int2(id.xy)), int2(id.xy));
            dir = straight ? look : refract(look, water_bend_face(int2(id.xy), at, s, look, n, c_ior), 1.0f / c_ior);
            above = s.at + n * s.skin;
            below = s.at - n * s.skin;
            to_surface = s.skin / max(-dot(dir, n), 1e-4f);
        } else if (way_kind == kWayWalls) {
            face = fall ? float3(1.0f, 1.0f, 1.0f) : pow(colour, 0.5f * kGlassTint);
            factor = pow(face, 1.0f / transmit_cos_inside(c_ior, saturate(-dot(n, look))));
            if (fall) {
                // A fall's sheet: in by its shading face (n), out by its back, whose rib tilts the other way (n turned
                // over the sheet's own normal: a rib is thickest along its crest, a lens across it), so what lies behind
                // wavers twice the one face's bend. Out by the sheet's flat back the rock behind Honeyhive's fall
                // hardly moved.
                // The face is the flow's (rt_waves.hlsli fall_field, laid in launch time), so the view through moves
                // down with the water, gathering speed as it falls (water_optics.hlsli fall_refract).
                // Bent by the water alone: the air between torn strands bends nothing (by its water cover, the look
                // eased back to straight on; bent whole there, the sky showed as warped patches through a cave's fall).
                // Turned by the ribs alone: the back the face turned over the sheet's smooth shape (a sheet of even
                // thickness turns nothing; its facets' edges no longer show).
                dir = normalize(lerp(look, fall_refract(look, n, shape_eye, c_ior), fall_w.water));
            }
        } else {
            // A crystal's three colours walk one way inside (the middle index's) and part only where they leave it. A
            // globe (water_body) does not: a hollow shell (kGlobeIor).
            dir = gem_sheet ? look : refract(look, n, 1.0f / seen_ior);
            // In along the face's own (geometric) normal: by the smooth normal, tilted at a bevel, the refracted way
            // could point out of the face and the step past the skin land outside a convex corner.
            if (!gem_sheet && dot(dir, dir) > 0.5f && dot(dir, facet) >= 0.0f) {
                dir = refract(look, facet, 1.0f / seen_ior);
            }
            from = s.at - facet * s.skin;
            if (gem_sheet) {
                // A gem's open sheet: in through its wall and out by its other side, parallel (the way on unbent), one
                // traverse; a ring's far wall on the way a second (its own face met along the look).
                inside = kThinGlass / max(abs(dot(look, facet)), kGemGrazeLeast);
                uint far_triangle;
                float2 far_where;
                float far_t;
                const float3 past = s.at + look * (kOwnLeastSkins * s.skin);
                if (own_face(self, past, look, 0.0f, kSeenReach, far_triangle, far_where, far_t, false)) {
                    // Its slant from the triangle's corners alone (a whole hit read inlines the material program again:
                    // RTQA-051's compile time).
                    const uint far_at = g_at.x + self * kItemBytes;
                    float3 wall[3];
                    float slant = 1.0f;
                    if (triangle_corners_eye(RT_WIDE(g_items, far_at), RT_WIDE(g_items, far_at + 16u), g_items.Load(far_at + 40u), far_triangle, wall)) {
                        const float3 across = cross(wall[1] - wall[0], wall[2] - wall[0]);
                        const float size = dot(across, across);
                        slant = size > 1e-18f ? abs(dot(look, across)) * rsqrt(size) : 1.0f;
                    }
                    inside += kThinGlass / max(slant, kGemGrazeLeast);
                }
                out_normal = -facet;  // the look on starts past the wall
            }
            // Turned back whole at the face (air in water past the critical angle): nothing passes; the mirror is
            // rt_clear.hlsl's (its Fresnel share 1 there).
            if (dot(dir, dir) < 0.5f) {
                if (colours == 3u) {
                    t[c] = 0.0f;
                } else {
                    t = float3(0.0f, 0.0f, 0.0f);
                }
                continue;
            }
        }
        const float3 went_in = dir;
        StonePlane stone[2];  // a deep stone: the planes its look meets inside
        stone[0].n = stone[1].n = -went_in;
        stone[0].own = 0.5f;
        stone[1].own = stone[0].edge = stone[1].edge = 0.0f;
        float3 seen = float3(0.0f, 0.0f, 0.0f);
        bool deep = false;       // water: no bed, the way endless
        bool deep_test = false;  // water: the last look meeting nothing is deep water
        bool turned_back = false;  // water: its far face threw the look back inside
        bool over_open = false;  // water: a channel's, nothing solid under it, seen through to what lies below
        bool shade = false;      // the walk ends on `last`
        bool bed = false;        // water: `last` is the bed, under the water (transmit_shade's fill)
        bool shore = false;      // water: the bed met on the eye's ray at the shore's edge, `shore_way` under water
        float shore_way = 0.0f;
        TransmitLook last;
        uint phase = kStepFirst;
        // A fall's sheet walks its last step alone: one look on into the scene along the way its face bends
        // (`dir`: in by its rippled face, out by the sheet's own), past no clear face (g_look_bare), shaded as every
        // walk's end (below).
#if RT_TRANSMIT_REFERENCE
        const uint inside_segments = kRefInsideSegments;
#else
        // The segments a walk runs inside a body (the performance Blueprint's ladder): four on Ultra (a crystal's light turned inside twice more
        // before it leaves, a bubble in water behind glass, a ring seen through a bowl), two on High and Medium, one on Low; past them its last
        // way's prefiltered light (below), never black.
        const uint inside_segments = rt_part_ultra(kPartTransmit) ? kPanesHigh : rt_part(kPartTransmit) >= 2u ? kPanesLow : 1u;
#endif
        const uint walk_steps = foam ? 1u : inside_segments + 1u;
        g_look_bare = foam;
        if (foam || gem_sheet) {
            phase = kStepLast;
        }
        const bool open_sheet = way_kind == kWayWater && !rt_eye_under() && rt_item_ring(at) != 0u;
        [loop] for (uint step = 0u; step < walk_steps; ++step) {
            // The step's own face: the first step's along the walk's ray (water's from under the surface), the
            // sheet's along the eye's ray through the surface; the last step has none.
            const bool sheet = phase == kStepSheet;
            const float3 own_from = way_kind == kWayWater ? below : from;
            const float own_reach = kSeenReach;
            uint own_triangle = 0u;
            float2 own_where = float2(0.0f, 0.0f);
            float own_far = own_reach;
            bool own_met = false;
            // The walk's first face leaves from the pixel's place, rebuilt from the depth or the guide's distance, a
            // skin behind it: where that place stands in front of the traced triangle by more than the skin (a curved
            // shell of few faces, the steps of the guide's distance) the walk met its own entry face again, and a body
            // turned out through it or back inside, pixel by pixel (the dots and stripes over Space Junk's crystal
            // cylinder and the planet in its glass ball, e53). That face is passed by kOwnLeastSkins skins; a face met
            // after another starts from that traced hit and passes none.
            if (phase != kStepLast) {
                const float least = !sheet && segment == 0u && phase == kStepFirst ? kOwnLeastSkins * s.skin : 0.0f;
                // A code-drawn water (a sea, a pool, a river: traced by its rings) seen from the air is one open sheet: nothing of its own
                // stands under it.
                g_sheets.sought = kMeetsGlass && ice && segment == 0u;
                if (!open_sheet && !sheet) {
                    own_met = own_face(self, own_from, dir, least, own_reach, own_triangle, own_where, own_far,
                                       kMeetsGlass && way_kind == kWayBody);
                }
                if (kMeetsGlass && way_kind == kWayBody && segment == 0u && phase == kStepFirst && own_met) {
                    chord = own_far;
                }
            }
            if (sheet) {
                if (ring_on_rail(rt_item_ring(at))) {
                    // A channel's water over the open is no sea without a floor: on, out by its flat underside, to what lies below. Ended
                    // as deep water, Sea Slide's ring past its sand was one flat teal and Loopdeeswoop's course a flat slate, whatever
                    // sky stood under them.
                    // A look that went straight in for a thing that moves behind the water (water_shows_mover) and met nothing solid: what the game
                    // moves behind a slide's track lies behind its whole drop. Straight in and bent on the way out, the drop was one great lens
                    // without a wave, the sky's blue in hard blocks and a torn edge past the turn. By the waves both ways, as everywhere else on it.
                    if (straight && ring_is_slide(rt_item_ring(at))) {
                        dir = refract(look, n, 1.0f / c_ior);
                    }
                    const float3 still = ring_still(rt_item_ring(at), s.at), up = dot(still, look) < 0.0f ? still : -still;
                    way = kTubeDepth / max(-dot(dir, up), 0.25f);
                    from = s.at + dir * way;
                    const float3 bent = refract(dir, up, c_ior);
                    dir = dot(bent, bent) > 0.0f ? bent : normalize(dir - up * dot(dir, up));  // past the turn: along it, no jump
                    over_open = true;
                    phase = kStepLast;
                    continue;
                }
                // Nothing met in the water, and no other face of it to leave by: water without end, its own light alone, which is what
                // a bed ever farther down fades to. Asked first whether the sheet itself stood within a skin of the pixel's place, a
                // place a skin off was left to what the game had drawn there: the Star Festival's moat was teal and starry navy by patches.
                deep = true;
                break;
            }
            // The step's look: the first step's for a solid thing before the face met (water's from above the
            // surface, to the face and back up to it; with no face, the bed anywhere along the ray), a body's out of
            // an open one from where it is; the last step's on into the scene.
            const bool first = phase == kStepFirst;
            const bool solid = first && (way_kind == kWayWater || own_met);
            const float3 look_from = first && way_kind == kWayWater ? above
                                     : kMeetsGlass && way_kind == kWayBody && !solid ? from + out_normal * s.skin
                                     // A pane's from before it, where nothing solid is: a bar two units behind it was passed.
                                     : kMeetsGlass && way_kind == kWayWalls && first && segment == 0u && !fall && !foam ? s.at - look * (kPaneBefore * s.skin)
                                                                      : from;
            const float look_reach = dyed && solid ? 0.0f
                                     : !solid || !own_met ? kSeenReach
                                     : way_kind == kWayWater ? own_far + 2.0f * to_surface
                                     : kMeetsGlass && way_kind == kWayWalls && !fall && !foam ? own_far + kPaneBefore * s.skin
                                                             : own_far;
            // A crystal's first look inside, for a solid it holds: along the eye's way bent kGemInteriorBend of the
            // facet's turn (the stone's far faces are walked along the refracted way itself, below).
            const bool gem_inside = crystal && kMeetsGlass && way_kind == kWayBody && solid && segment == 0u;
            const float3 look_dir = gem_inside ? normalize(lerp(look, dir, kGemInteriorBend)) : dir;
            // The step's look, and on the water's first step the bed's after it where the look found none or found it
            // too far: one textual call in a [loop], each turn's look set by the turn before (stage: 0 the step's own,
            // 1 the depth's bed, 2 the shelf's sand, 3 the shore's drawn surface). Each call of transmit_look is
            // inlined whole with its ray queries; four in a row made the pass's code 4 looks long, and the driver took a
            // minute to make the pass on a cold cache.
            TransmitLook k = (TransmitLook)0;
            uint stage = 0u;
            float3 q_from = look_from, q_dir = look_dir;
            float q_reach = look_reach;
            bool q_solid = solid, q_waters = solid && (way_kind == kWayWalls || (kMeetsGlass && way_kind == kWayBody && !crystal));
            float3 bed_at = float3(0.0f, 0.0f, 0.0f);
            float eye_way = -1.0f, shelf_off = 0.0f, past_mover = 0.0f;
            [loop] for (uint turn = 0u; turn < 5u; ++turn) {
                g_look_under = under_glass && !q_solid;
                // From over the surface (`above`) a bubble counts past it; what stands nearer the eye's ray met.
                g_bubble_from = way_kind == kWayWater && q_solid && all(q_from == above) ? s.skin / max(-dot(q_dir, n), 1e-4f) : 0.0f;
                g_bubble_water = way_kind == kWayWater;
                g_bubble_seek = g_bubble_water || !rt_item_is_bubble(at);
                // Through a pane or a stone the eye sees what the game draws there: a box whose near faces are culled shows its inside
                // (the last fight's blocks: a green lid the game never draws lay over the lit bars).
                g_ray_cull = kMeetsGlass && !water && !water_body ? RAY_FLAG_CULL_BACK_FACING_TRIANGLES : RAY_FLAG_NONE;
                const TransmitLook got = transmit_look(q_from, q_dir, q_reach, cone, q_solid, q_waters);
                g_ray_cull = RAY_FLAG_NONE;
                g_bubble_from = 0.0f;
                g_bubble_water = false;
                g_bubble_seek = false;
                g_look_under = false;
                if (stage == 0u) {
                    if (got.moving && way_kind == kWayWater && !straight && !(past_mover > 0.0f)) {
                        const float still_far = water_nearest(q_from, q_dir, got.far_, q_reach, false);
                        past_mover = still_far > 0.0f ? max(still_far - kMoverBack, 0.0f) : got.far_ + kMoverPast;
                        q_from += q_dir * past_mover;
                        q_reach = max(q_reach - past_mover, 1.0f);
                        continue;
                    }
                    k = got;
                    k.far_ += past_mover;
                } else if (got.met && !got.moving) {
                    k = got;
                    if (stage == 3u) {
                        dir = look;
                        shore = true;
                        shore_way = max(eye_way, 0.0f);
                    } else {
                        dir = got.dir;
                        to_surface = s.skin / max(-dot(dir, n), 0.05f);
                        if (stage == 2u) {
                            // From the shelf's edge down to the drawn floor's own depth (the depth's bed, eye_way past
                            // the surface) over kShelfReach of the way from the edge: the edge's way at the edge, the
                            // floor's by the reach, where the traced floor further out takes over (s4: by the edge's
                            // slope alone the way stayed a shelf's, a step where the traced pool floor began).
                            const float look_way = max(k.far_ - to_surface, 0.0f);
                            const float edge_way = kShelfSlope * shelf_off;
                            const float floor_way = clamp(eye_way - look_way, edge_way, kFloorFarthest);
                            shelf_way = edge_way + smoothstep(0.0f, kShelfReach, shelf_off) * (floor_way - edge_way);
                        }
                    }
                }
                if (!(way_kind == kWayWater && first)) {
                    break;
                }
                bool more = false;
                if (stage == 0u) {
                    bed_at = place_at(int2(id.xy));
                    eye_way = dot(bed_at, bed_at) > 0.0f ? length(bed_at) - length(s.at) : -1.0f;
                    const float bent_way = k.met ? k.far_ - to_surface : 1e30f;
                    if (eye_way > 0.0f && bent_way > kBedWays * eye_way + kBedSlack) {
                        const float3 to_bed = bed_at - above;
                        q_reach = length(to_bed);
                        q_from = above;
                        q_dir = to_bed / q_reach;
                        q_reach += kBedSlack;
                        stage = 1u;
                        more = true;
                    }
                }
                // A floor the game draws that the tracer does not hold (the depth has a bed behind the surface, but no
                // look meets it: Beach Bowl's pool floor past its sand shelf): the bed goes on down from the nearest
                // traced shelf's edge (shelf_near), the look aimed at the shelf's sand, the way under water that look's
                // plus kShelfSlope of the way from the edge, the deep share rising with it. Left bottomless there, the
                // pool beside the shelf took the game's deep paint whole at the sand mesh's edge: a straight seam
                // between the shallows and the pool across the cove (RTAAA-036; seen in a debug view: no look met,
                // the depth's bed behind, a shelf near). Water over the open (no bed in the depth: a ring, a ball, a sea
                // over the void) keeps its own way. After the shore's look: where the depth's bed is a traced surface (the
                // shelf's own side under the eye's ray) that look meets it; taken by the shelf's look first, the side's
                // shaded face showed through no water, a brown line along the shelf's edge (s4 to m13). So does water whose depth holds the sky or the far plane (no
                // floor: eye_way not under kFloorFarthest; at infinity the ramp below was 0 x inf, a NaN pixel along
                // Beach Bowl's shoreline, RTAAA-042).
                if (!more && stage <= 1u) {
                    stage = 2u;
                    float3 shelf_bed;
                    if (!k.met && eye_way > 1.0f && eye_way < kFloorFarthest && !rt_eye_under() &&
                        shelf_near(above, n, shelf_bed, shelf_off)) {
                        const float3 to_bed = shelf_bed - above;
                        q_reach = length(to_bed);
                        q_from = above;
                        q_dir = to_bed / q_reach;
                        q_reach += kBedSlack;
                        more = true;
                    }
                }
                if (!more && stage == 2u) {
                    stage = 3u;
                    // A sheet under the shore's edge: the water mesh runs on under the sand, and the pixel's point lies
                    // within the depth's slack behind the drawn sand (kClearSlack). The look from over that point starts
                    // inside the sand and meets nothing, which read as deep water: a dark line along every shore. Its bed
                    // is the drawn surface on the eye's ray, met by a look along that ray from just in front of it, and
                    // the way under water the eye's past the surface (none where the sand stands in front of it), so the
                    // water thins to nothing at the sand's edge.
                    if (!k.met && dot(bed_at, bed_at) > 0.0f) {
                        const float bed_far = length(bed_at);
                        const float back = max(0.01f * bed_far, 2.0f);
                        q_from = look * max(bed_far - back, 0.0f);
                        q_dir = look;
                        q_reach = 2.0f * back;
                        more = true;
                    }
                }
                if (!more) {
                    break;
                }
                q_solid = true;
                q_waters = false;
            }
            if (!solid || k.met) {
                // The end: a solid thing met, or the look on into the scene.
                last = k;
                shade = true;
                if (way_kind == kWayWater && first) {
                    bed = true;
                    way = shore ? shore_way : max(k.far_ - to_surface, 0.0f) + shelf_way;
                } else if (kMeetsGlass && way_kind == kWayBody && solid) {
                    inside += k.far_;
                    before = gem_inside ? kGemBefore : 1.0f;
                } else if (kMeetsGlass && way_kind == kWayBody && first && !gem_sheet) {
                    // No face to leave by (an open mesh walked as a solid): one wall's way at its thickness and the
                    // slant, never none (a way of 0 gave the stone none of its own light).
                    inside += max(thickness, kThinGlass) / max(abs(dot(dir, out_normal)), kGemGrazeLeast);
                }
                break;
            }
            if (!own_met) {
                phase = kStepSheet;  // water, neither met
                continue;
            }
            // On through the face met.
            const TransmitFace h = transmit_face(self, own_triangle, own_where, own_far, own_from, dir);
            if (way_kind == kWayWater) {
                way = own_far + to_surface;
                const float3 bent = refract(dir, h.ns, c_ior);  // h.ns faces the ray: inside; water to air
                const bool leaves = straight || dot(bent, bent) > 0.0f;
                const float exit_skin = max(0.003f * length(h.at), 0.5f);
                from = h.at + (leaves ? -h.ns : h.ns) * exit_skin;
                dir = straight ? look : leaves ? bent : reflect(dir, h.ns);
                deep_test = true;
                turned_back = !leaves;
                phase = kStepLast;
            } else if (way_kind == kWayWalls) {
                const float c2 = abs(dot(h.ns, look));
                // The far wall is a pane too (kPaneSlab): its two faces pass (1 - F) / (1 + F) between them. Its inside,
                // a concave mirror facing the eye (h.ns faces the ray), sends the sun back through the near wall: the
                // second highlight every glass ball and dome shows, by the same slab's reflectance.
                const float far_f = transmit_fresnel(c_ior, c2);
                if (kMeetsGlass && klass == kClassGlass && !fall && rt_sun_traced()) {
                    const ShadeMaterial m_in = shade_material(float3(0.0f, 0.0f, 0.0f), max(h.roughness, kPaneGlint), 0.0f, c_ior,
                                                              float3(0.0f, 0.0f, 0.0f), 0u);
                    const ShadeLobes lobes_in = shade_lobes(m_in, max(dot(h.ns, -dir), kShadeNvLeast));
                    inner_glint += factor * shade_highlight(m_in, lobes_in, h.ns, -dir, rt_sun_about(h.ns), g_sun.w) * max(g_sun_light.rgb, 0.0f) *
                                   sun_v * (2.0f / (1.0f + far_f));
                }
                // A soap film's far side takes its share in rt_clear.hlsl, with the near side's, by its colours there.
                factor *= pow(face, 1.0f / transmit_cos_inside(c_ior, c2)) * (film ? 1.0f : (1.0f - far_f) / (1.0f + far_f));
                from = h.at + look * max(0.003f * length(h.at), 0.5f);
                phase = kStepLast;
            } else {
                if (crystal && !placed) {
                    placement = h.vertex / max(max(h.vertex.r, max(h.vertex.g, h.vertex.b)), 0.002f);
                    placed = true;
                }
                inside += own_far;
                if (deep_stone) {
                    // Looked into as far as the second of its planes (deep_light).
                    StonePlane met;
                    met.n = dot(h.ng, dir) < 0.0f ? h.ng : -h.ng;
                    met.own = float(rt_hash(own_triangle * 7u + 3u) & 0xFFFFu) / 65535.0f;
                    const float3 corner = float3(1.0f - own_where.x - own_where.y, own_where);
                    const float wide = max(0.016f, 1.5f * abs(g_ray.x) * -s.at.z / max(own_far, 1.0f));
                    met.edge = 1.0f - smoothstep(0.25f * wide, wide, min(corner.x, min(corner.y, corner.z)));
                    [flatten] if (segment == 0u) {
                        stone[0] = met;
                    } else {
                        stone[1] = met;
                    }
                    ++segment;
                    if (segment >= min(inside_segments, 2u)) {
                        trapped = true;
                        break;
                    }
                    dir = reflect(dir, met.n);
                    from = h.at + met.n * s.skin;
                    out_normal = met.n;
                    phase = kStepFirst;
                    continue;
                }
                from = h.at;
                out_normal = -h.ns;  // h.ns faces the ray, inside
                // Whether the way leaves or turns back by the middle index, so a crystal's colours take one way inside
                // (each by its own index, the walks met other faces and turned back at others: the stone torn into red,
                // green and blue blocks, Koopa Jr.'s bow crystal); each leaves by its own (its fire), the middle's way
                // where its own turns back at the edge of the critical angle.
                const float3 bent = refract(dir, h.ns, seen_ior);
                if (dot(bent, bent) > 0.0f) {
                    const float3 own_bent = refract(dir, h.ns, c_ior);
                    dir = dot(own_bent, own_bent) > 0.0f ? own_bent : bent;
                    phase = kStepLast;
                } else if (crystal && !deep_stone && segment + 1u >= inside_segments && rt_optics(at).body < kGemClearMost) {
                    // A clear stone's last way goes out as it runs: its facets show what stands there. By the sky's mean they were
                    // even panes of one colour, and the stone looked frosted.
                    phase = kStepLast;
                } else {
                    dir = reflect(dir, h.ns);  // total internal reflection: on inside
                    from = h.at + h.ns * s.skin;
                    out_normal = h.ns;
                    ++segment;
                    if (segment >= inside_segments) {
                        // Turned back inside on its last segment: the light along it stays in the stone (the bevels'
                        // rays). It is the stone's own light (below), never a look from inside on into the scene,
                        // which met the stone's own faces or nothing: black lines and dots along every bevel.
                        trapped = true;
                        break;
                    }
                    phase = kStepFirst;
                }
            }
        }
        // A walk that ended in no look (its steps or its turns inside spent): what lies along its last way is open
        // space as the screen draws it, never black. Trapped inside a body: what that light gathers along its chords,
        // the stone's own scattered light, and the sky it last turned toward off the rim (below).
        if (trapped) {
            shade = false;
        } else if (!shade && !deep) {
            seen = under_glass ? rt_under_scattered(1.0e30f, sun_v) : rt_sky_picture(dir);
        }
        // Water: how far its way goes to the open water's own colour (bottomless).
        // Out through its own far face onto no solid or cut-out thing: a body of water in the open (a ring of it, a
        // ball: Sea Slide's OceanRing, an OceanSphere) shows what lies past it through its own way, the sky through the
        // tube; a far face many clear ways off is the underside of a sea over the void (OceanBowl), deep water as an
        // open sheet. Between kThroughWays and kBottomlessWays the one gives way to the other. A water sphere is the
        // same: the sky past it through its own way, as clear as the stage's water (the owner, 12-08: clear, never
        // bluer). Held to deep water whole, as the game's inner wall paints it, Bonefin's ball (some 4000 units
        // across, a half of its clear way) read an opaque teal with the fortress faint in it and its paint laid at full
        // cover.
        const bool open_end = deep_test && !(last.far_ < kSeenReach);
        const float bottomless = deep || (turned_back && open_end) ? 1.0f : !over_open && open_end ? smoothstep(kThroughWays, kBottomlessWays, way / rt_water_clear()) : 0.0f;
        // The look's whole read, one textual rt_hit_read (each is a copy of the material program's evaluator in the
        // pass: RTQA-051): the hit (or the dome) the walk ends on, its shape alone read on the way (RT_LOOK_SHAPE), read
        // whole here: its colour and its program's. The reference's paths read every hit as they go.
#if !RT_TRANSMIT_REFERENCE
        if (shade && last.l.pending) {
            RtHit h;
            rt_hit_read(last.l.read_item, last.l.read_triangle, last.l.read_where, last.l.read_t, last.l.read_origin,
                        last.l.read_dir, last.l.read_cone, h);
            if (last.l.pending_dome) {
                last.l.shown = last.l.eye ? rt_dome_drawn(h) : rt_dome_light(h);
            } else {
                last.l.h = h;
            }
            last.l.pending = false;
        }
#endif
        if (shade) {
#if !RT_TRANSMIT_REFERENCE
            if (last.l.hit) {
                // The thing met, shaded once whichever light reaches it: one hit shading in the pass's code, not two (each
                // inlined whole: the driver took a minute to make the pass from them, cold). The bed under water: its light
                // as the water gives it (bed_light, under_fill), the sun along its way refracted into the water (water_sun,
                // bed_sun), its depth the way along the refracted ray by its cosine to the surface's normal. Anything else
                // met: transmit_light's light (the screen's where it shows the hit, else the radiance cache's, else the
                // sky's mean), the sun along its way in air with one ray's visibility where it faces it.
                // The sun by one shadow ray whichever it is (each textual ray query is another copy in the pass): the bed's
                // to the surface along the sun's way refracted (bed_sun_way), anything else's to the sun (rt_hit_sun's,
                // where it faces it). None traced: the key is the authored light; no way into the water: none.
                float3 o, toward;
                float3 v = float3(1.0f, 1.0f, 1.0f), sun_from = float3(0.0f, 0.0f, 0.0f);
                float sun_reach = kRtFarAway;
                uint sun_self = 0xFFFFFFFFu;
                bool sun_ray, lit = false, held = false;  // `lit`: `o` holds its lamps; `held`: its cell's lamps and sun are known, `direct`
                float3 direct = float3(0.0f, 0.0f, 0.0f);
                // The water over the bed lies by its still surface: the sun's way down to the bed, its depth and what its light leans toward are
                // by that. By the wave the eye's own ray came in through, the sun of each pixel came to the bed another way: the pier's
                // shadow at Beach Bowl and the lines on the sand were torn to hard-edged flakes.
                const float3 up = bed ? water_still(int2(id.xy), at, s.at, look) : n;
                const float bed_depth = way * saturate(-dot(dir, up));
                bed_down = bed ? bed_depth : 0.0f;
                // What its waves do to the light on that floor they do over a pool's depth, not over the unit the model has.
                pool = bed && !rt_eye_under() ? painted_pool(rt_item_ring(at), abs(dot(last.l.h.ng, up)), bed_depth) : 0.0f;
                still = bed && !rt_eye_under() && still_pool(rt_item_ring(at));
                const float lit_depth = lerp(bed_depth, max(bed_depth, kPoolFloor), pool);
                uint options = kRtShadeLightWhole;
                if (bed) {
                    const float3 fill = under_fill(way, sun_v) + bed_light(last.l.h, up, way, sun_v);
                    o = max(rt_sharc_find_drawn(last.l.h.at, last.l.h.ns, max(rt_sky_about(last.l.h.ns), fill),
                                                rt_sample3(id.xy, g_more.y, kSampleBedCell), seed), fill);
                    toward = water_sun(up);
                    sun_ray = rt_sun_traced() && dot(toward, toward) != 0.0f;
                    if (rt_sun_traced() && !sun_ray) {
                        v = float3(0.0f, 0.0f, 0.0f);
                    }
                    bed_sun_way(last.l.h, up, toward, lit_depth, sun_from, sun_reach);
                } else {
                    o = transmit_light(last.l.h, true, kMeetsGlass && rt_clear_from_cell(way_kind != kWayWater), id.xy, seed, lit, held, direct);
                    if (kMeetsGlass && before < 1.0f) {
                        o = max(o, kGemHeld * rt_lum(max(g_sun_light.rgb, 0.0f) + max(g_sky_light.rgb, 0.0f)));
                    }
                    options |= rt_gem_solid(g_at.x + last.l.h.item * kItemBytes) ? kRtShadeMirrorGiven : 0u;  // its mirror: rt_studio below
                    toward = rt_sun_about(last.l.h.ns);
                    sun_ray = !held && rt_sun_traced() && rt_hit_facing(last.l.h) > 0.0f;
                    v = held ? float3(0.0f, 0.0f, 0.0f) : v;  // (within `direct`)
                    rt_hit_sun_way(last.l.h, sun_from, sun_self);
                }
                // Through water one of the cell's lights, standing for all by what each lays there (rt_grid_one: the layer's filter over
                // time averages which); through glass and crystal, which show its grain, every one, shadowed by the strongest two (rt_grid_light_whole's walk),
                // or by none (rt_clear_lamp_rays: Medium's glass, all of Low). Then the
                // sun. All of them turns of one loop, their rays by one textual shadow walk (each textual ray query is another copy of the
                // walk in the pass: RTQA-051).
                const bool one_lamp = way_kind == kWayWater, lamp_rays = rt_clear_lamp_rays(kMeetsGlass && !one_lamp);
                const uint lamp_self = rt_hit_self(last.l.h);
                RtGridWhole lamps = rt_grid_whole_begin(last.l.h.at, last.l.h.ns, lamp_self, !one_lamp && !lit && lamp_rays);
                const uint turns = lit || held ? 0u : one_lamp ? 1u : lamps.turns;
                [loop] for (uint k = 0u; k <= turns; ++k) {
                    const bool sun_turn = k == turns;
                    float3 light = float3(0.0f, 0.0f, 0.0f), ray_from = sun_from, ray_dir = toward;
                    float ray_reach = sun_reach;
                    uint ray_self = sun_self, ray_mask = rt_sun_mask((last.l.h.item_flags & kItemLit) != 0u);
                    float4 place = float4(0.0f, 0.0f, 0.0f, 0.0f);
                    bool ray = sun_ray;
                    if (!sun_turn) {
                        bool lit = false;
                        [branch] if (one_lamp) {
                            lit = rt_grid_one(last.l.h.at, last.l.h.ns, lamp_self, seed, light, ray_from, ray_dir, ray_reach, ray_self, place);
                        } else {
                            lit = rt_grid_whole_light(lamps, k, lamp_self, light, ray_dir, ray_reach, ray_self, place);
                            ray_from = lamps.from;
                        }
                        if (!lit) {
                            continue;
                        }
                        ray_mask = kMaskSolid | kMaskCutout;
                        ray = lamp_rays && ray_reach > 1.0f;  // rt_grid_light_whole's: a reach of 1 or less lets the light through
                    }
                    float3 through = float3(1.0f, 1.0f, 1.0f);
                    // rt_through's walk for a light (its own body passed over, its model's other parts shadowing it), rt_through_of's for the sun.
                    if (ray && shadow_walk(ray_from, ray_dir, ray_reach, ray_mask, ray_self, !sun_turn)) {
                        through = float3(0.0f, 0.0f, 0.0f);
                    }
                    if (!sun_turn) {
                        rt_grid_whole_took(lamps, light, through);
                    } else if (sun_ray) {
                        v = bed ? bed_sun(up, toward, lit_depth, through, sun_v)
                                : rt_hit_sun_blended(sun_from, toward, through);
                    }
                }
                // The waves' net of light on the bed (bed_caustic), in two turns of one loop: the sun's, where its way crosses the surface; then
                // the net from straight above, for the share of its light the sun's lines do not carry: all of it in shade, in a still pool the sky's too.
                float net = 1.0f;
                const uint nets = !bed ? 0u : rt_eye_under() ? 1u : 2u;
                [loop] for (uint turn = sun_ray ? 0u : 1u; turn < nets; ++turn) {
                    const float skylight = rt_lum(max(o, 0.0f)), sunlight = rt_lum(max(g_sun_light.rgb, 0.0f) * v);
                    const float shade = turn == 0u ? 1.0f : max(1.0f - saturate(rt_lum(v)), still ? skylight / max(skylight + sunlight, 1e-4f) : 0.0f);
                    if (!(shade > 0.01f)) {
                        break;
                    }
                    const bool deep_net = still && turn != 0u;
                    // The pixel as it lies on the bed, drawn out along a low look to four times its width at the most.
                    const float drawn = -last.l.h.at.z * sea_drawn_angle() / max(abs(dot(normalize(last.l.h.at), up)), 0.25f);
                    const float lines = bed_caustic(last.l.h.at + (turn == 0u ? toward * sun_reach : up * lit_depth), up,
                                                    deep_net ? max(lit_depth, kPoolFocus) : lit_depth,
                                                    sea_water(rt_item_ring(at), g_items.Load(at + 60u), lit_depth), drawn,
                                                    deep_net ? 0.0f : 2.0f * g_sun.w * lit_depth);
                    if (turn == 0u) {
                        v *= lines;
                    } else {
                        net_whole = lines;
                        net = lerp(1.0f, net_whole, kShadeNet * shade);
                    }
                }
                if (bed) {
                    last.l.h.ns = bed_leaned(last.l.h.ns, up);  // every ray and read by its own normal is behind it
                }
                seen = last.l.added + last.l.tint * rt_hit_radiance_sun_d(last.l.h, options, o, toward, v, held ? direct : rt_grid_whole_end(lamps), seed);
                if (rt_gem_solid(g_at.x + last.l.h.item * kItemBytes)) {
                    const float facet = saturate(dot(last.l.h.ns, last.l.h.view));
                    seen += last.l.tint * rt_studio(reflect(-last.l.h.view, last.l.h.ns), last.l.h.ns) * (0.08f + 0.92f * pow(1.0f - facet, 5.0f));
                } else if (kMeetsGlass && !water && !water_body && last.l.h.metal > 0.5f) {
                    // A polished metal in glass mirrors the light every polished stone is shown in: by the even light about it alone
                    // the gold star in its ball was flat orange paint.
                    float over;
                    seen += last.l.tint * rt_lin(last.l.h.base) * rt_coat_studio(reflect(-last.l.h.view, last.l.h.ns), last.l.h.ns, over) * (1.0f - smoothstep(0.2f, 0.5f, last.l.h.roughness));
                }
                if (bed) {
                    seen *= net;
                    // The swash's band under the waterline: sand the game's art paints dry, wet (water_meniscus.hlsli);
                    // deeper beds' art is painted as the game shows them under water.
                    seen *= wet_bed_factor(swash_wetness(bed_depth, kSwashReach));
                }
            } else {
                seen = last.l.added + last.l.tint * last.l.shown;
            }
#else
            // A thing that stands in ice (its far wall, a frozen flame) is lit through the ice: the sun wanders in it, so the shade on its
            // skin comes down soft and never black. By a ray of its own the uneven wall cut every shadow's edge ragged.
            if (ice && phase != kStepLast) {
                s_rt_sun_seen = float4(lerp(kIceShade.xxx, float3(1.0f, 1.0f, 1.0f), sun_v), 1.0f);
            }
            seen = transmit_shade(last, float3(0.0f, 0.0f, 0.0f), false, seed);
            s_rt_sun_seen = float4(0.0f, 0.0f, 0.0f, 0.0f);
#endif
        }
        if (way_kind == kWayWater) {
            // The water's own optics alone (audit 03 §5.4; RT-AAA spec, Rule 0): what is seen through `way` units of it
            // by Beer-Lambert over its absorption and its particles' scattering, and the light the water itself sends
            // toward the eye over that way (water_glow); deep water (bottomless) the medium's own light over an endless
            // way. No picture of the game's is laid over it: the game's paint of its water stands for the depth and the
            // colour this way traces, and laid at a share over the traced way it took the game's tint twice and wrote a
            // repeating ripple grid over Beach Bowl's shallows (100007).
            const WaterMedium medium = water_medium();
            const float sunlit = wave_sunlit(at, s.at, n, shape_eye);
            const float3 endless = water_glow(medium, dir, n, 1.0e30f, sun_v, sunlit);
            const float3 thin = rt_eye_under() ? float3(1.0f, 1.0f, 1.0f) : thin_water_tint(medium, way, kThinWaterWay);
            const bool ball = !rt_eye_under() && water_ball(rt_item_ring(at));
            float3 own = water_glow(medium, dir, n, way, sun_v, sunlit);
            if (still) {
                own *= lerp(1.0f, net_whole, kPoolNet);
            }
            float3 through = seen * water_through(medium, way) * thin + own;
            if (bed && !rt_eye_under() && !ball) {
                through = deep_over(through, endless, bed_down);
            }
            t = bottomless >= 1.0f ? endless : lerp(through, endless, bottomless);
            if (!rt_eye_under() && ring_on_rail(rt_item_ring(at))) {
                t = channel_water(t, seen);
                if (ring_is_slide(rt_item_ring(at))) {
#if RT_TRANSMIT_REFERENCE
                    const float net = 1.0f;
#else
                    const float net = bed_caustic(s.at, water_still(int2(id.xy), at, s.at, look), kSlideNet, sea_water(rt_item_ring(at), g_items.Load(at + 60u), kSlideNet),
                                                  -s.at.z * sea_drawn_angle(), 0.0f);
#endif
                    t = slide_water(t, n, sun_v, net);
                }
            }
            // Thin over ground, its surface goes (rt_clear.hlsl lays the white water over it whole): the same way that
            // colours it. Never to nothing here, so the white water of a shore's last units still has a pixel to lie on.
            if (bed && !rt_eye_under()) {
                share = max(share * lerp(water_edge_share(way), 1.0f, pool), 1.0f / 255.0f);
            }
        } else if (foam) {
            // A fall's sheet (audit 03 §6.3): what lies behind as its flowing face bends it (the walk's one look, `seen`,
            // by fall_refract) and, where the water is (rt_waves.hlsli fall_water_at), through the sheet's water (kFoamVeil
            // units over its slant, the stage's water: a lagoon's or a spring's) with its white water lit as foam is
            // (foam_light: every colour alike) by its share; the gaps between torn strands are air, the view straight
            // through. T is the whole view through: rt_clear.hlsl lays the surface's Fresnel mirror over its clear water.
            const WaterMedium medium = water_medium();
            const float sheet = fall_w.way / transmit_cos_inside(c_ior, saturate(-dot(n, look)));
            const float3 sun_lit = rt_sun_traced() ? max(g_sun_light.rgb, 0.0f) * sun_v : float3(0.0f, 0.0f, 0.0f);
            float3 froth;
            const float3 light = fall_light(s.at, n, sun_lit, rt_grid_light_whole(s.at, n, 0xFFFFFFFFu, rt_clear_lamp_rays(false)), froth);
            // Its surface's Fresnel share, as rt_clear.hlsl's for the same face (n_eye, the item's index): the mirror's.
            const float mirror = meniscus_fresnel(saturate(-dot(n_eye, look)), ior, 1.0e4f);
            seen = fall_river(s.at, look, fp, seen, froth, fall_w.air);
            t = lerp(seen, fall_water_light(medium, seen, sheet, light, froth, fall_w.white, mirror), fall_w.water);
            foam_passed = 1.0f - fall_foot;
            fall_sum += t;
        } else if (way_kind == kWayWalls) {
            t = factor * seen + inner_glint;
            if (fall) {
                // Falling water: the veil's way through it (its thickness over the refracted slant) is water, one
                // medium with the sea, kFoamVeil units of it, and its white water by its share, where the water is; the
                // wet cliff behind shows through the air between its strands, as a fall's sheet's (above).
                const WaterMedium medium = water_medium();
                const float sheet = fall_w.way / transmit_cos_inside(c_ior, saturate(-dot(n, look)));
                const float3 sun_lit = rt_sun_traced() ? max(g_sun_light.rgb, 0.0f) * sun_v : float3(0.0f, 0.0f, 0.0f);
                float3 froth;
                const float3 light = fall_light(s.at, n, sun_lit, float3(0.0f, 0.0f, 0.0f), froth);
                // A wall's veil: rt_clear.hlsl shades it as glass, whose own mirror takes its share of the whole.
                t = lerp(t, fall_water_light(medium, t, sheet, light, froth, fall_w.white, 0.0f), fall_w.water);
            }
        } else if (water_body) {
            // Water held in glass (a water globe: Snow Cap's, Space Junk's water planets; a row of water's index and a
            // solid's thickness): its row's colour over its thickness taken over the way inside (Beer-Lambert), and in
            // place of what it takes the water's own light, every body of water's scattering colour (kWaterBody) under
            // the stage's light, by the share the way covers (rt_water_cover's rule over the globe's own absorption).
            // Its shell turns the look nowhere (kGlobeIor), and the stage's lamps light its water as the sky and the sun do. By the stage's sea (12,390 units to 1/e) a globe's chord took almost
            // nothing: its colour is its row's (RTAAA-024).
            const float3 keep_water = exp(log(clamp(colour, 1e-4f, 1.0f)) / max(thickness, 1.0f) * kGlassTint * inside);
            const float cover_water = 1.0f - dot(keep_water, float3(0.2126f, 0.7152f, 0.0722f));
            t = seen * keep_water + cover_water * rt_water_body() *
                                    (max(g_sky_light.rgb, 0.0f) + max(g_sun_light.rgb, 0.0f) * sun_v +
                                     rt_grid_light_whole(s.at, n_eye, 0xFFFFFFFFu, rt_clear_lamp_rays(true)));
        } else {
            // Over its thickness, or its first chord where the record gives none (a crystal's shell row).
            const float body_thick = gem_sheet ? kThinGlass : thickness >= kThinGlass ? thickness : max(chord, 1.0f);
            // A gem's volume (its row's body: a jade, a sapphire, an amber, Space Junk's cyan): one radiative-transfer
            // law, as a water globe's. What lies behind passes by Beer-Lambert (T below), and the stone's own light
            // builds along the way inside, scatter_w = (1 - e^(-inside / thickness)) x its body: a thin edge clear,
            // a thick heart a deep glowing colour, lit by gem_in_scatter. Ice's body
            // is the share its bubbles take of a straight look over its thickness, by the same law; a body of no body clear whole.
            const float gem_body = (gem || ice) && !air_bubble ? rt_optics(at).body : 0.0f;
            // A slab's is clear to its far wall, tinted by the way alone: its milky light lies in its facets (rt_clear.hlsl).
            const bool ice_own = ice && gem_body < kIcePainted;
            // A cut stone's way counts once over, long or short: one tint for every crystal, whatever its size.
            const float way = crystal ? body_thick * (trapped && gem_body < kGemClearMost ? kGemTurned : before) : inside;
            const float3 placed_cast = colour * saturate(placement);
            const float cast_high = max(placed_cast.r, max(placed_cast.g, placed_cast.b)), cast_low = min(placed_cast.r, min(placed_cast.g, placed_cast.b));
            // A stone of no hue is clear and sends back nothing: the grey shell of a fading Star Bit hid the blue one inside it. One
            // the game draws solid is silver: it takes of every colour what a dyed one takes of two, and its light inside is white.
            const bool grey = crystal && cast_high - cast_low < 0.05f * cast_high, silver = grey && rt_gem_solid(at);
            const bool hueless = grey && !silver;
            // A clear stone's own light stands at its rims, where the look runs longest in it: even over a whole face it was a veil
            // (Gateway's bell, whose star and tubes stand beside the glass).
            const bool clear_cut = crystal && gem_body < kGemClearMost;
            const float rim = clear_cut && !deep_stone ? 2.0f * pow(1.0f - abs(dot(n_eye, look)), 2.0f) : 1.0f;
            const float shown = clear_cut ? rt_gem_shown(at) : 1.0f;
            const float tint_share = clear_cut && !silver && !deep_stone ? shown * gem_tint_share(cast_high, cast_low) : 1.0f;
            const float scatter_w = ice_own || hueless ? 0.0f : tint_share * rim * (1.0f - exp(-way / max(body_thick, 1.0f))) * gem_body;
            const float keep = float(g_items.Load(at + 60u) & 255u) / 255.0f / max(shown, 1e-3f);  // (what is shown is in the cast)
            // A deep stone (core::kRtGemDeep, the ruby): of its own hue too only kGemDeep passes.
            // A dyed stone (a Star Bit) has its own colour as it is: made pure, its blue was violet.
            float3 cast = silver ? kSilverPasses.xxx : deep_stone ? gem_hue(placed_cast) * kGemDeep : clear_cut ? lerp(float3(1.0f, 1.0f, 1.0f), gem_hue(placed_cast), tint_share) : crystal ? placed_cast : colour;
            // What a clear stone lets through takes the share shown; the light it sends back itself has its whole hue: by the share too it
            // was a grey haze over what stands behind.
            float3 own_cast = cast;
            if (clear_cut && !hueless && !silver && !deep_stone) {
                const float whole = tint_share / max(shown, 1e-3f), place = gem_place_blue(look);
                own_cast = lerp(float3(1.0f, 1.0f, 1.0f), gem_hue(placed_cast), whole) * float3(1.0f, lerp(1.0f, place, whole), 1.0f);
                cast.g *= lerp(1.0f, place, tint_share);
            }
            const float3 sigma = -log(crystal ? lerp(float3(1.0f, 1.0f, 1.0f), cast, keep) : cast) /
                                 body_thick * kGlassTint;
            // The stone's own light: its albedo (the art's colour at the pixel, or its record's: rt_clear_body_art) times
            // what lights it inside.
            // A creature of ice (half a body or more) is ice of its own paint, what its bubbles send back over it.
            const float3 own_art = crystal ? 0.9f * (silver ? 1.0f.xxx : own_cast) : scatter_w > 0.0f ? rt_clear_body_art(at, g_layer_base.Load(here)) : float3(1.0f, 1.0f, 1.0f);
            const float3 own_body = ice ? ice_out(ice_body(kIceSeenBack)) * max(own_art, kIcePaintLeast) : own_art;
            const float3 own = scatter_w > 0.0f ? own_body * (gem_in_scatter(s.at, n_eye, look, sun_v) + (crystal ? gem_shine(n_eye, dir) : 0.0f)) : float3(0.0f, 0.0f, 0.0f);
            // Trapped light (turned back inside on its last segment, its chords counted in `inside`): what comes round
            // to it off the stone's rim, the sky's mean (a bounce has no one direction; by the sky along its last way one
            // colour of a crystal's three, trapped where the others left, stood out in red wedges), seen through the
            // stone, under the same light the stone scatters on every other way.
#if RT_TRANSMIT_REFERENCE
            const float3 behind = trapped ? float3(0.0f, 0.0f, 0.0f) : seen;  // past kRefInsideSegments turns: spent
#else
            const float3 behind = trapped ? rt_sky_mean() : seen;
#endif
            // The share scattered is taken from the way straight through (the single-scatter albedo's split): by adding
            // it over what passed whole, a clear cut crystal took a milky veil over the thing it holds.
            float3 sheets = float3(0.0f, 0.0f, 0.0f);
            float past_sheets = 1.0f;
            if (ice_own) {
                sheets = ice_sheets(went_in, n_eye, inside, ice_light(sun_v, max(g_sun_light.rgb, 0.0f), rt_sky_mean(), dot(n_eye, rt_sun_about(n_eye))), past_sheets);
                share = ice_lit_kept(way);  // how much of the light in its facets stands before what is seen (rt_clear.hlsl)
            }

            float3 passed = sheets + past_sheets * lerp(behind * (ice_own ? ice_dye(way) : exp(-sigma * way)), own, scatter_w);
            if (crystal && !hueless && gem_body < kGemClearMost) {
                const float held = 1.0f - exp(-way / body_thick), least = kGemLeast * held * rt_lum(own);
                // More of it where what is behind is of the hue the stone takes out (gold behind a blue one).
                const float3 taken = 1.0f - cast;
                const float against = smoothstep(1.0f, 1.4f, dot(passed, taken) / max(dot(taken, float3(1.0f, 1.0f, 1.0f)) * rt_lum(passed), 1e-4f));
                passed = lerp(passed, cast * (rt_lum(passed) / max(rt_lum(cast), 0.2f)), (shown < 1.0f ? kGemOwnClear : lerp(kGemOwnHue, kGemOwnMost, against)) * held * tint_share);
                passed += tint_share * min(rim, 1.0f) * kGemLeast * held * own * exp(-rt_lum(passed) / max(least, 1e-4f));
            }
            if (deep_stone) {
                passed = gem_hue(placed_cast) * gem_in_scatter(s.at, n_eye, look, lerp(sun_v, 1.0f, kDeepOpen)) * deep_light(n_eye, look, went_in, stone[0], stone[1]);
            }
            if (colours == 3u) {
                t[c] = passed[c];
            } else {
                t = passed;
            }
        }
    }
    n = n_eye;
    if (foam) {
        t = fall_sum / float(kFallLooks);
    }
#if RT_TRANSMIT_REFERENCE
    {
        // Summed while nothing moves (the reference's own restarts start it again), held at the most samples.
        const float4 before = g_t_before.Load(here);
        const float count = (g_pass.z & 1u) != 0u ? 0.0f : before.a;
        const float paths = float(max(uint(g_pass_value[0].x), 1u));
        if (count >= g_pass_value[0].y) {
            t = before.rgb;
            g_t_mean[id.xy] = rt_finite(before);
        } else {
            t = (before.rgb * count + t * paths) / (count + paths);
            g_t_mean[id.xy] = rt_finite(float4(t, count + paths));
        }
    }
#endif
    // A light not finite (a NaN, an infinity) counted where it is made, before rt_radiance shows it as black and the clear
    // layer's filter over time hides it under its neighbours (rt_apply.hlsl counter 52, `--finite` of
    // tools/rt_aaa_invariants.py): counted only on the screen's own pass, a NaN of the clear layer never reached it, and
    // 146 black pixels along Beach Bowl's shore passed it (RTAAA-042).
    rt_count_sum(52u, rt_is_finite(t) && rt_is_finite(share) ? 0u : 1u);
    // A fall: a its frame's share, 1 - foam_passed / 2 (from a half, all of the frame passed, to 1, none).
    g_out[id.xy] = float4(rt_radiance(t, 64.0f), foam ? 1.0f - 0.5f * saturate(foam_passed) : rt_finite(share));
#endif
}

// The pixels a thread traces: its own, and on the checkerboard its row partner where the board left it out with no
// traced pixel of its surface beside it (rt_checker_lone). One call in a loop: the body inlined once (twice, the SPIR-V
// of rt_transmit.hlsl overflows its ids). Each pixel is told apart (transmit_kind) before the loop, which runs only for
// the traced: told apart inside it, a pixel with no clear surface still paid the loop's set-up, and a stage with almost
// none (Sand Clock) took 9.7 ms of transmit a frame on Apple's M6 at 2560x1440.
[numthreads(8, 8, 1)]
void main(uint3 group : SV_GroupID, uint3 within : SV_GroupThreadID) {
    // Every pixel of its tile, or this frame's half of the checkerboard (rt_checker.hlsli).
    const uint3 id = rt_checker_pixel(clear_tile_thread(kBuildTiles, group.xy, within.xy, g_pass.y != 0u));
    uint width, height;
    g_out.GetDimensions(width, height);
    const uint3 partner = rt_checker_partner(id);
    const bool also = g_pass.y != 0u && partner.x < width && partner.y < height &&
                      rt_checker_lone(int2(partner.xy), g_guide, width, height);
    const bool mine = transmit_takes(id);
    bool theirs = false;
    if (also) {
        theirs = transmit_takes(partner);
    }
    const uint traced = (mine ? 1u : 0u) | (theirs ? 2u : 0u);  // bit 0 its own pixel, bit 1 its partner
    [loop] for (uint n = (traced & 1u) != 0u ? 0u : 1u; n < ((traced & 2u) != 0u ? 2u : 1u); ++n) {
        transmit_pixel(n == 0u ? id : partner, n != 0u);
    }
}
