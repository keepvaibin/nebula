// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The constants every pass of a frame's traced light reads (rt_walk.cpp RtFrameConstants, field for field): b0, the
// frame's, written once a frame and shared by every pass and both layers; b1, the pass's own (RtPassConstants).
#ifndef NEBULA_RT_FRAME_HLSLI
#define NEBULA_RT_FRAME_HLSLI

#include "rt_safe.hlsli"
#include "rt_body_light.hlsli"
#include "rt_bubble.hlsli"

cbuffer FrameConstants : register(b0) {
    float4 g_ray;       // rt_eye_ray
    float4 g_depth;     // rt_eye_z
    float4 g_viewport;  // the scene's viewport in target pixels
    uint4 g_at;         // where each buffer's first byte is: items, sets, drops, tiles
    uint4 g_more;       // x: the drops' entries' first byte (in the tiles' buffer); y: the frame's number (the noise's
                        // turn); z: bit 0 the sun is traced, bit 3 retired (the sky rays: 22.10), bit 5 mirrors (what
                        // glass, metal and gloss show of the scene), bit 6 the actors' point lights are emitters (the
                        // light set's own lamp is put out), bit 7 the emitters alone (--diagnostics rt-added: no sun, no
                        // sky), bit 12 the camera under water (the game's report: water is seen from inside), bit 13 the
                        // landing cue under the player (rt_apply.hlsl), bit 22 the scene's target in linear light (rt_tone.hlsli), bit 23 the sun both ways (rt_sun_about). Bits 1, 2, 4, 9 and 14 are retired (the set's
                        // lamp, the drops, the second layer: g_pass.x; the motion and sky views of the old light pass's
                        // compose, NEBULA_RT_VIEW now). w: ray tracing's parts as the
                        // player set them (rt_part), bit 12 the reference preset.
    uint4 g_grid;       // tiles across, tiles down, pixels a tile, how many of the emitters are strands (the first ones, in no tile)
    float4 g_sun;       // xyz: the direction to the shadow sun; w: the tangent of its half angle
    float4 g_stage;     // x y: the surfaces' decals (a uint's bits each: their first byte in the items' buffer, sixteen
                        // words each, and how many; rt_surface.hlsl, pbr/surface_decal_core.hlsli); z: the game's time at the frame in seconds, wrapped at an hour (the caustics'
                        // drift); w: the drop light's tangent (kDropTan 0.035, 2 degrees): the landing cue's edge
    float4 g_look;      // x y z: the waves' world origin (the anchor g_world_from_eye is taken from: rt_common.hlsli
                        // rt_wave_world); w: the stage's water clear (green's 1/e way under water, units; rt_stages.tsv,
                        // 1770 by default): the same above the water and under it
    uint4 g_glow;       // the emitters (48 bytes each: centre, radius; colour, reach; slot): x their first byte in the
                        // drops' buffer, y their tiles' and z their entries' first byte in the tiles' buffer, w how many
    uint4 g_mesh_at[3]; // where each arena's first byte is in its buffer (eight of them), then the rows'
    float4 g_sky;       // rgb: what a ray shows where it meets nothing, not even the dome read from the eye
                        // (rt_shade.hlsli rt_look, the miss rule); w: the closure's table of shares in the
                        // items' buffer, its first byte as bits (surface_closure.hlsli pbr_dfg)
    float4 g_up;        // xyz: the player's up in the eye's space (where the sky is)
    float4 g_ray_before;   // rt_eye_ray of the frame before
    float4 g_before[3];    // the frame before's eye space from this frame's (rows of a 3x4 matrix): for a pixel whose
                           // mesh the pass cannot read, only the camera's move is known
    uint4 g_kept;          // x: the first byte, in the drops' buffer, of where each emitter of the frame before is in
                           // this frame's list (a uint each; past the list: gone), then (from x + max(y, 1) x 4)
                           // where each emitter of this frame's list was in the frame before (float4 each: centre in
                           // that frame's eye space, reach; reach 0: it was not there); y: how many the frame before had;
                           // z 1: there is a frame before to read (the filters' history and the reservoirs'); w the
                           // pictures a second over 60 (a float: rt_history_scale)
    uint4 g_clip;          // the clip areas' volumes (clip_shows): x their first byte in the items' buffer
                           // (after the items; 64 each: the rows from the eye to the unit shape, then the shape), y how
                           // many, z where the clipped map parts show: 1 inside a volume, 2 outside every one, 0 whole; w the mirror sprites'
                           // block's first byte there (rt_reflect.hlsl mirror_sprites), 0 none
    float4 g_sun_light;    // rgb: the light on a face square to the sun as the raster sums it: the key light of the
                           // light set most of the scene is lit by (K, 0 to 1; GX's channel, program.hlsli light_term)
    float4 g_sky_light;    // rgb: the lighting sky's, as the raster sums it: the ambient those draws read (A, 0 to 1);
                           // w: the stage's white, the luminance that is 1 in the scene's units, cd/m2
    float4 g_sky_faces;    // x 1: the sky picture is drawn this frame (g_sky_picture, rt_shade.hlsli rt_sky_picture); z: the first
                           // byte of the water rings' table in the items' buffer, a uint's bits, 0 none
                           // (rt_common.hlsli rt_hit_triangle)
    // The radiance cache's world space (rt_sharc.hlsli). The eye's space is the camera's, which moves every frame; the
    // cache's cells stay put in the world. Rows of a 3x4 matrix taking a point of the eye's space to the world's, its
    // translation from the anchor (a point snapped to kSharcAnchorStep near the camera, moved only when the camera
    // goes far: the floats stay small at +-50,000 units).
    float4 g_world_from_eye[3];
    float4 g_sharc_anchor;  // xyz: the camera in the anchor's world space (the cells' size grows with the distance
                            // from it); w: the near cells' size in units (kSharcNearCell, 15 by default)
    uint4 g_sharc;          // x: the stage's hash (a new one: the cache was cleared); y: bit 0 the cache is there,
                            // bit 1 static points may write it this frame, bit 2 its cells age (the view moved); z: the update rays' stride (one pixel in
                            // z by z, 4: a sixteenth); w: the most samples a cell's mean holds (32)
    float4 g_water;         // x: the stage's calm (rt_water.tsv wave_scale: 1 the open sea, 0.25 to 0.45 a spring or
                            // a pool; 0: 1); y: unused (g_water_absorb.w); z w: its current, units a second along the level plane (a river,
                            // a ring of water: WaterRoad, OceanRing; 0 still water)
    float4 g_lens[4];       // the four nearest black holes' cores, the nearest first (rt_apply.hlsl rt_lens): xyz the centre in the eye's
                            // space, w the radius (0: none)
    float4 g_water_absorb;  // the stage's water (water_plan.h kWaterOptics, rt_stages.tsv water): xyz its absorption to green's,
                            // w the share of its colour in its loss
    float4 g_water_body;    // rgb what it sends back where deep; w its particles' way, in clear ways
    float4 g_fall;          // x: the stage's water kind's fall, its green absorption a unit of its sheet; y its bubbles'
                            // scattering a unit, every colour alike (water_plan.h fall_absorb, fall_scatter); zw unused
    float4 g_sky_glow;      // the lighting sky past the drawn one (rt_sky.hlsli rt_sky_lit): rgb the soft glow's mean; w the
                            // share of the drawn picture in it (the stage row's sky gain)
    float4 g_sky_up;        // xyz: the world's up, in the eye's space (the glow is brighter above); w: rt_sky_lighting
    float4 g_sky_bright;    // xyz: the sky's brightest part, in the eye's space (and toward it)
    float4 g_sky_body;      // rgb: the light of the stage's second body where it lies (rt_sky.hlsli), black: none
    float4 g_sky_body_way;  // xyz: the way to it, in the eye's space; w the cosine of its radius
    float4 g_room;          // rgb: the light a closed room's own air carries (rt_room.hlsli rt_room_light), light units; black: none
    float4 g_water_falls[8];      // where water falls in (rt_sea.hlsli sea_falls): the falling water's centre (the world), w its reach (0: none)
    float4 g_sky_axis;      // xyz: the way the sky's mean is counted about (rt_count_dome_directions), in the world, one for a whole
                            // stage (rt_walk.h RtSkyAxis); 0: none known yet
    float4 g_water_low;     // xyz: the box every water face a ray can meet lies in this frame, in g_world_from_eye's world
    float4 g_water_high;    // (rt_walk.h RtWaterBox; rt_shade.hlsli rt_water_on_way). g_water_low.w: rt_eye_sheet; g_water_high.w unused
    float4 g_eye_sea;       // on a frame of halves (rt_eye_halves) the way out of the water by the eye, in its space, and its height over the sea; else 0
};

// sRGB's decode (the pictures the programs read are linear; the raster's colours, its ambient and its key alike).
// Unclamped above 1, as traced_lin.
float3 rt_lin(float3 c) {
    c = max(c, 0.0f);
    return lerp(pow((c + 0.055f) / 1.055f, 2.4f), c / 12.92f, step(c, 0.04045f));
}

// The camera stands under water (g_more.z bit 12): a constant in a build made for one side of the surface (RT_EYE_UNDER). On a frame of halves the
// pixel's look does (rt_eye_side).
static bool s_rt_eye_other = false;  // this pixel's look begins on the other side than the eye
bool rt_eye_under() {
#ifdef RT_EYE_UNDER
    return RT_EYE_UNDER;
#else
    return ((g_more.z & 4096u) != 0u) != s_rt_eye_other;
#endif
}
// A frame of halves: the camera goes through the water's face (rt_walk.h rt_eye_halves). An eye that is a point is on one side of it alone, and
// between two pictures the whole of it went over; so on these frames the eye is a lens: a pixel's look begins kEyeLens ahead, over the sea or
// under it as that place is, and the picture has the wave's line across it, water under it and air over it.
static const float kEyeLens = 25.0f;  // rt_walk.h kRtEyeLens
bool rt_eye_halves() {
    return any(g_eye_sea.xyz != 0.0f);
}
// One of them whose water is drawn as it is, a level sheet of the stage's own model that no ring stands for (Deep Dark's pools).
bool rt_eye_sheet() {
    return g_water_low.w != 0.0f;
}
void rt_eye_side(bool under) {
    s_rt_eye_other = under != ((g_more.z & 4096u) != 0u);
}
// How far `place` stands over the sea's face, by the way the face lies at the eye.
float rt_sea_over(float3 place) {
    return dot(g_eye_sea.xyz, place) + g_eye_sea.w;
}

// The way toward the sun's middle where the eye is: under water bent down through the surface by Snell's law, so a low sun still
// stands 41 degrees up there and lights a bed from over it. By its way in the air Beach Bowl's sand took it all but edge on, dim, under long shadows.
float3 rt_sun_axis() {
    const float l2 = dot(g_up.xyz, g_up.xyz);
    if (!rt_eye_under() || l2 <= 0.25f) {
        return g_sun.xyz;
    }
    const float3 up = g_up.xyz * rsqrt(l2);
    const float mu = dot(g_sun.xyz, up);
    const float3 across = (g_sun.xyz - up * mu) / kRtWaterIor;
    return normalize(lerp(g_sun.xyz, across + up * sqrt(saturate(1.0f - dot(across, across))), smoothstep(0.0f, 0.1f, mu)));
}

// The way toward the sun that lights a surface turned to `n`. One sun: its way, for every surface. A stage between two
// suns that stand across from each other (bit 23: Melty Molten's lava, over it and under it, each wide enough to fill its
// half of the sky; pbr::StageLight::Sun::both_ways): by both, each by the part of it over the surface's own horizon. A body
// that wide lights a surface from the way whose cosine is the share it gives it (rt_body_light.hlsli rt_body_way), so a wall
// between the two takes light of either. Both ways are the stage's, fixed in the world. The air takes g_sun.xyz itself.
static const uint kSunBothWays = 1u << 23u;  // rt_walk.h kRtSunBothWays
float3 rt_sun_about(float3 n) {
    return rt_body_way(rt_sun_axis(), g_sun.w, (g_more.z & kSunBothWays) != 0u, n);
}
// Its shadow ray's way there where its body is wide (rt_body_wide(g_sun.w)): to the parts of it that light the surface.
float3 rt_sun_ray_about(float3 n, float2 u) {
    return rt_body_ray(rt_sun_axis(), g_sun.w, (g_more.z & kSunBothWays) != 0u, n, u);
}

// The sun's visibility where it is not traced (a stage without a sun, the sun part off): the share of the lighting
// sky the point's I holds, at most 1 (a room's key is hidden by what hides its sky: under a table, in a corner).
float3 rt_untraced_v(float3 i) {
    const float3 kLum = float3(0.2126f, 0.7152f, 0.0722f);
    const float sky = dot(g_sky_light.rgb, kLum);
    const float v = sky > 1e-5f ? saturate(dot(i, kLum) / sky) : 1.0f;
    return float3(v, v, v);
}

cbuffer PassConstants : register(b1) {
    uint4 g_pass;          // x: the layer (0 the opaque surfaces, 1 the nearest blended surface a pixel); y: a filter's
                           // step in pixels; z 1: a filter's last step; w: free for the pass (the second layer's
                           // passes: bit 0, the layer has a frame before: rt_history)
    float4 g_pass_value[3];  // free for the pass
};

// The item table (rt_walk.cpp rt_tables: thirty-two uints an item, kItemBytes; word 28 its cutout states (rt_common.hlsli
// cutout_state); word 27 its colour map's level bias (a
// float: rt_map_bias); word 26 its fog (rt_fog_of); words 23 and 24 its optics and reflection tint (rt_common.hlsli rt_optics, rt_env_tint); word 21 its painted reflection's block, a byte in this buffer, 0 none: rt_glue.cpp rt_environment). Flags (word 1): bit 0 lit (its program sums the key
// at the pixel), 1 takes the game's drop shadows, 2 a surface of the scene, 3 a sheet drawn from both sides, 4 the sky
// (shown as it is); bits 8 up its light set from 1.
static const uint kItemBytes = 128u;  // rt_walk.h kRtItemWords
// Item word 15 bit 28 (rt_record.h kRtLookShowsItself): a painted material whose light is painted in, not de-baked.
static const uint kLookShowsItself = 1u << 28u;
// Item word 15 bit 29 (rt_record.h kRtLookHotHue): lit as a surface, and showing itself where its art is hot (rt_hot_hue).
static const uint kLookHotHue = 1u << 29u;
// Item word 15 bit 30 (rt_record.h kRtLookEnvAdded): its painted reflection's stage adds over the colour before it.
static const uint kLookEnvAdded = 1u << 30u;
// Item word 15 bit 31 (rt_walk.h kRtLookFur): a furred part's skin (FurCtrl's shapes), lit as strands (rt_fur.hlsli).
static const uint kLookFur = 1u << 31u;
// How hot an art's colour (in the display's encoding) reads, 0 to 1: a hue from red to orange (0 to 40 degrees), strong
// (saturation over 0.5) and bright (value over 0.5), each edge eased over a few steps so a texel at the edge does not
// flicker. Bonefin's column is one material for its dark rock and the lava veins in it: the veins glow, the rock is lit.
static const float kHotHueMost = 40.0f, kHotHueEase = 4.0f, kHotLeast = 0.5f, kHotEase = 0.05f;
float rt_hot_hue(float3 c) {
    c = saturate(c);
    const float most = max(c.r, max(c.g, c.b)), least = min(c.r, min(c.g, c.b)), chroma = most - least;
    if (chroma <= 1e-4f || c.r < most) {
        return 0.0f;
    }
    const float hue = 60.0f * (c.g - c.b) / chroma;  // red the largest: -60 to 60 degrees
    const float saturation = chroma / most;
    return smoothstep(-kHotHueEase, 0.0f, hue) * (1.0f - smoothstep(kHotHueMost - kHotHueEase, kHotHueMost + kHotHueEase, hue)) *
           smoothstep(kHotLeast - kHotEase, kHotLeast + kHotEase, saturation) * smoothstep(kHotLeast - kHotEase, kHotLeast + kHotEase, most);
}
static const uint kItemLit = 1u, kItemGround = 2u, kItemSurface = 4u, kItemThin = 8u, kItemSky = 16u;
// Bit 6: a map part its clip areas show (g_clip): a ray meets it where it shows alone. Bit 7: its program alpha-tests
// (can discard): a clipped part without it is whole where it shows.
static const uint kItemClipped = 64u, kItemAlphaTested = 128u;
// g_clip.z's bit for the clip areas' edge glow (rt_glue.cpp kRtClipEdge): its colour (rgba) follows the volumes, its
// picture is bound at t8 (rt_apply.hlsl g_edge_picture).
static const uint kClipEdge = 16u;
// Bits 28, 29: the kind of light set that lights it, as the raster's draw flags 2048 and 4096 say (a character's,
// strong, weak or coin set; the planet set): the share's tint bound a ray takes (rt_shade.hlsli rt_tint_bound). The
// set's number (bits 8 up) stays under bit 28.
static const uint kItemSetCharacter = 1u << 28u, kItemSetPlanet = 1u << 29u;
// Bit 25 (rt_walk.h kRtItemRinged): a water draw whose body the stage's traced rings take (RtWaterScene's displaced
// rings of the whole sea, RtWalk::refit_water): no ray meets its own triangles, and the clear layer's visibility names
// the rings where the eye's ray meets them, never this draw (rt_water_vis.hlsli). The rings are placed under the first
// such draw of their body; a ray that meets them names that item and a triangle of a ring, not of the item's mesh.
// A glass item marked so is an effect's bubbles: no raster draws them, the eye's ray finds their own triangles.
static const uint kItemRinged = 1u << 25u;
// An item's word 25, its byte in the row (rt_item_changes.h): bit 0 where it changes by itself, a lamp that pulses, a picture that runs over it, water; bit 1
// where it is a glowing line of the lamps' list.
static const uint kItemChangesAt = 100u, kItemChanges = 1u, kItemLine = 2u;
// The clear layer's visibility word (rt_primary_vis.hlsl) for a pixel the eye's ray meets a body's rings on: its y bit
// 31, its other bits the ray's distance (rt_eye_ray's units, a float's bits: never negative, never all ones) in place
// of a triangle, which the rings' are not of the item's mesh (rt_surface.hlsl surface_ring_pixel).
static const uint kVisRingHit = 1u << 31u;
static const uint kItemNoTriangle = 0xFFFFFFFFu;  // a pixel's word that names its item alone
// How far a planet's drawn (curved) face may stand in front of its traced (plain) triangles, of the depth
// (rt_primary_vis.hlsl, rt_surface.hlsl).
static const float kPlanetBulge = 0.03f;
// A leaf: a cut-out card drawn from both sides (a leaf, a petal, a grass card), never a character's: the sun passes
// part of itself through it to the side the eye sees. A solid draw with its culling off (Mario's sleeves and cuffs,
// a cape) is lit as any solid, from the side the eye sees alone: taken as a leaf, his sleeves glowed red in shade.
bool rt_item_leaf(uint item_flags) {
    return (item_flags & (kItemThin | kItemAlphaTested)) == (kItemThin | kItemAlphaTested) && (item_flags & kItemSetCharacter) == 0u;
}
// A two-sided cutout (a leaf, a petal, a flower card; D5): its sun ray starts this far out, so the cards of one clump do
// not black each other out, and its far side takes this share of the sun (light through a petal or a leaf: a green
// leaf passes some 0.05 to 0.2 of visible light, hit_record.rs FOLIAGE_THROUGH).
static const float kCardClear = 30.0f, kCardThrough = 0.2f;
// A crown of leaves or a cloud (item word 14 bits 26-31: its share of the sun on its far side x 63) is lit from
// both sides by that share; its sun ray, and a card's, passes every triangle of its own item (occluder_at_but's `own`
// with kOwnWhole).
static const uint kOwnWhole = 0x80000000u;
// Material classes (nebula_model.h NEBULA_HIT_*).
static const uint kClassGloss = 1u, kClassMetal = 2u, kClassGlass = 3u, kClassEmissive = 6u, kClassPainted = 7u, kClassTranslucent = 8u,
                  kClassWater = 9u, kClassWaterFoam = 10u;
// What S.material's b says of a pixel beside its class (rt_common.hlsli).
static const uint kSurfaceLit = 16u, kSurfaceEmissive = 32u, kSurfaceUnder = 64u, kSurfaceTwoSided = 128u;
// Whether a pixel of a surface takes no traced light, by that b: a thing that shows itself, whose light is the game's picture's own; under a clear coat it still mirrors.
// The lamps, the lines and the denoiser leave it out.
bool rt_takes_none(float material) {
    const uint bits = uint(material * 255.0f + 0.5f);
    return (bits & kSurfaceEmissive) != 0u && (bits & 15u) != kClassGloss;
}

// What V raw's distance says where nothing stood on the sun's ray: the largest half float.
static const float kSunUnasked = -1.0f;  // the sun pass's distance on an opaque surface turned from the sun: no ray, its V no sample (rt_sun.hlsl)
static const float kNoOccluder = 65504.0f;

bool rt_second_layer() {
    return g_pass.x != 0u;
}

// Pictures a second against 60: clamp(pictures a second / 60, 0.5, 4). Whatever remembers light from picture to picture holds it for as many
// seconds at any rate by this (rt_history.hlsli rt_lasts): the denoiser's averages, the reservoirs, the radiance cache, the clear layer, the air.
float rt_history_scale() {
    const float scale = asfloat(g_kept.w);
    return scale > 0.0f ? scale : 1.0f;
}

// The frames behind a history after a picture held for longer than a quarter of a second (rt_walk.h kRtIntervalLongest; bit 25 of
// g_more.z, set by the walk): what it shows may be old, so it counts as kRevalidated frames at most and is checked as it is used; else its
// own. At two frames, one slow picture (a stage's piece loading) showed every still surface's grain again. A cut's history is none
// at all (g_kept.z).
static const uint kLongGap = 1u << 25u;
static const float kRevalidated = 8.0f;
float rt_revalidated(float frames) {
    return (g_more.z & kLongGap) != 0u ? min(frames, kRevalidated) : frames;
}

// Ray tracing's parts as the player set them (RtPart's order): 0 off, 1 low, 2 medium, 3 high.
static const uint kPartSun = 0u, kPartLights = 1u, kPartIndirect = 2u, kPartReflect = 3u, kPartTransmit = 4u, kPartVolume = 5u;
uint rt_part(uint part) {
    return g_more.w >> (part * 2u) & 3u;
}
// The part at Ultra (high with its Ultra bit, core::kRtPartUltraShift): the sun two rays to its disc (rt_sun.hlsl), the
// air two rays to the sun (rt_volume.hlsl). How many pixels a part's rays start from is the walk's (core::rt_half_rays).
bool rt_part_ultra(uint part) {
    return (g_more.w >> (16u + part) & 1u) != 0u;
}

// Whether the layer's images of the frame before hold its surfaces (the camera did not cut; the second layer was
// traced the frame before too).
bool rt_history() {
    return g_kept.z != 0u && (g_pass.x == 0u || (g_pass.w & 1u) != 0u);
}

#endif
