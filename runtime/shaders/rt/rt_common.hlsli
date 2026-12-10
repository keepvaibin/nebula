// SPDX-License-Identifier: GPL-3.0-only
// What the passes of a frame's traced light share (rt_surface, rt_sun, rt_lights, and the passes of the
// sky, reflections, the light volume and the reference): the frame's bindings by register, the mesh memory and how a
// pixel or a ray finds its triangle there, rays, and the surface images' encodings. A pass declares its own images
// (t9-t20 read, u0-u7 written); what it does not use the compiler leaves out of it.
#ifndef NEBULA_RT_COMMON_HLSLI
#define NEBULA_RT_COMMON_HLSLI
#include "rt_waves.hlsli"

#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_sample.hlsli"
#include "rt_sky.hlsli"
#include "shade_core.hlsli"

RaytracingAccelerationStructure g_scene : register(t0);
// Twenty-eight uints an item (rt_walk.cpp rt_tables, kItemBytes; words 14-19 rt_frame.hlsli and rt_shade.hlsli read): its slot; its flags and light set; its mesh for a pixel that wants its
// triangle: the arena bound (8 up: none), its attributes' and indices' first bytes there, an index's bytes, its
// positions' first byte, its matrix's first row; for an alpha-tested material its first map among the textures (all
// ones: none) and the alpha from which it is there; its matrix stream's first byte from 1 (0: the one row places every
// vertex; else a uint a vertex names the matrix, six rows each from the item's first row); what a ray that meets it
// shows: its material's class, flags, roughness and metal, a byte each; its colour under full light, a byte a channel,
// and the share of its look a painted reflection carries; the first row its matrix had the frame before; two spare;
// word 22 its own light (rt_item_light); word 23 its optics (rt_optics) and word 24 its painted reflection's colour
// (rt_env_tint), rt_record.h; word 25 its colour program's maps (rt_program_colour, rt_glue.cpp rt_program_maps); word
// 26 its fog (rt_fogged).
ByteAddressBuffer g_items : register(t1);
// Item word 27 of the item at `at_item`: the level bias the raster's sampler adds to its colour map (item word 8;
// rt_glue.cpp rt_map_bias): the material's own LOD bias, and for levels drawn by hand the frame's lines over the game's.
// The bias of a map read at its first level only (rt_glue.cpp kRtFirstLevelBias: its sampler takes no other): every
// read floors its level at 0, so the footprint's level less 15 is the first.
static const float kRtFirstLevelBias = -15.0f;
float rt_map_bias(uint at_item) {
    const float bias = asfloat(g_items.Load(at_item + 108u));
    return bias == bias && abs(bias) < 16.0f ? bias : 0.0f;
}

// The game's fog over what a draw shows, in the display's values (item word 26: its block's byte in this buffer, 0 none;
// rt_glue.cpp rt_fog): its colour by its amount at the eye's depth along the view (the raster's w), as the draw's program
// lays it (program.hlsli fog_amount, its curves, program_fog_curve). An orthographic type (10-15) reads the depth
// between its near and far, which for the camera's own planes is that depth again.
// rt_fog_of: the fog's colour (rgb) and amount (a, 0 none); rt_fogged lays it.
float4 rt_fog_of(uint at_item, float depth) {
    const uint block = g_items.Load(at_item + 104u);
    if (block == 0u) {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    const float4 range = asfloat(g_items.Load4(block));
    const uint tint = g_items.Load(block + 16u);
    float f = saturate((depth - range.x) / max(range.y - range.x, 1.0e-6f));
    switch ((tint >> 24u) & 7u) {
    case 4u: f = 1.0f - exp2(-8.0f * f); break;
    case 5u: f = 1.0f - exp2(-8.0f * f * f); break;
    case 6u: f = exp2(-8.0f * (1.0f - f)); break;
    case 7u: f = exp2(-8.0f * (1.0f - f) * (1.0f - f)); break;
    default: break;
    }
    return float4(float(tint & 255u), float(tint >> 8u & 255u), float(tint >> 16u & 255u), 255.0f * f) / 255.0f;
}
float3 rt_fogged(uint at_item, float3 shown, float depth) {
    const float4 fog = rt_fog_of(at_item, depth);
    return lerp(shown, fog.rgb, fog.a);
}
// The waves' world (rt_waves.hlsli): a point of the eye's space in the world's, g_world_from_eye from its anchor plus
// the anchor (g_look.xyz), so every body of water shares one field whatever its model's matrix; a direction each way
// (the view is a rotation).
float3 rt_wave_world(float3 p) {
    const float4 h = float4(p, 1.0f);
    return float3(dot(g_world_from_eye[0], h), dot(g_world_from_eye[1], h), dot(g_world_from_eye[2], h)) + g_look.xyz;
}
float3 rt_world_dir(float3 d) {
    return float3(dot(g_world_from_eye[0].xyz, d), dot(g_world_from_eye[1].xyz, d), dot(g_world_from_eye[2].xyz, d));
}
float3 rt_eye_dir(float3 w) {
    return g_world_from_eye[0].xyz * w.x + g_world_from_eye[1].xyz * w.y + g_world_from_eye[2].xyz * w.z;
}
// A lit draw's own light against the frame's (item word 22, rt_glue.cpp rt_item_light): the game lights each draw by
// its own set's key and its material's ambient, the traced sun and sky are the set most draws read. Its sky over the
// frame's sky, channel by channel (a byte each: 16 steps a doubling, 1 at 128), and its sun over the frame's sun (x 32);
// 1 where the word is 0.
struct RtItemLight {
    float3 sky;
    float sun;
    bool whole;  // lit whole (kRtOwnWhole): the sun's strength alone, not its hue (rt_own_sun)
};
// Word 22 of a draw the game shows whole on every side that the tracer lights by the frame's light (rt_glue.cpp
// kRtOwnWhole, rt_whole_light: a colour that does not rise with light, a de-baked painted one): the frame's own light
// raised so its face square to the key is whole (ratios and sun alike, 1 where the stage's key reaches white), bit 31
// clear where every draw's own light has it set.
RtItemLight rt_item_light(uint at) {
    // A character's light set is the game's rig for it (a key that follows the camera, an ambient up to 9 times the
    // frame's: Sea Slide's penguins, Mario), not light of the world: a lit character takes the frame's, as the ground
    // under it. One drawn whole (bit 31 clear: painted, colour_unlit) keeps its word: the whole flag and the frame's
    // raise for a dim stage, else it took the sun's hue (Buoy Base's Gearmo pink to orange-brown, 0.58x luma).
    const uint stored = g_items.Load(at + 88u);
    const uint word = (g_items.Load(at + 4u) & kItemSetCharacter) != 0u && (stored >> 31u) != 0u ? 0u : stored;
    RtItemLight own;
    own.sky = word != 0u ? exp2((float3(float(word & 255u), float(word >> 8u & 255u), float(word >> 16u & 255u)) - 128.0f) / 16.0f)
                         : float3(1.0f, 1.0f, 1.0f);
    own.sun = word != 0u ? float(word >> 24u & 127u) / 32.0f : 1.0f;
    own.whole = word != 0u && (word >> 31u) == 0u;
    return own;
}
// The sky and bounce light `held` as a draw with its own ambient takes it: less of it where the ambient is lower; where
// higher, the extra ambient as open sky (`open_`: how open it is near by) over the bounce as traced, so a bright pod's
// fill does not multiply the sun its neighbours bounce.
RtItemLight rt_item_light_frame() {
    RtItemLight own;
    own.sky = float3(1.0f, 1.0f, 1.0f);
    own.sun = 1.0f;
    own.whole = false;
    return own;
}
// The sun as a draw takes it: a draw lit whole its strength alone (its luminance, grey), as the game shows its colour
// whole by no light: by the frame's key's hue Lava Reactor's de-baked rocks lost their blue to its orange key (1, 0.66,
// 0) where the game shows them blue-grey. Its shade, the lamps' and lava's own coloured light, as they are.
float3 rt_own_sun(RtItemLight own, float3 sun) {
    return own.whole ? dot(sun, float3(0.2126f, 0.7152f, 0.0722f)).xxx : sun;
}
// The extra (own.sky the ratio of the raster's own ambient to the frame's) is in the frame's ambient colour
// (g_sun_curve[0], the display's) at the lighting sky's strength; the sky's where it is not known. In the sky's colour a character lit
// mostly by its own high ambient (the key adds little before the raster's clamp) took the sky picture's hue: Sea
// Slide's penguins lavender, their navy and white gone, Mario's face blue.
float3 rt_frame_ambient(float3 sky) {
    const float3 luma = float3(0.2126f, 0.7152f, 0.0722f);
    const float3 a = pow(saturate(g_sun_curve[0].rgb), 2.2f);
    // its hue, at the sky's strength (the frame's lighting sky is the art's ambient share at the dome's hue)
    return g_sun_curve[0].w != 0.0f && dot(a, luma) > 1e-5f ? a * (dot(max(sky, 0.0f), luma) / dot(a, luma)) : sky;
}
// A draw's own ambient over the frame's gives a face turned from the sun the art's fill (g_sun_curve[1].w: the frame's
// ambient share in linear light, before the sky's floor) by its ratio, less what the sky gives it already. By the
// floored sky times the ratio a white ambient on a day stage (Heavenly Beach's sand and grass, the sky raised to a share
// of the sun) took 7 times a sky already brighter than the art's fill: white sand, flat lime grass, 1.4 times the game.
// Where the art's fill is not known, the sky by the ratio.
float3 rt_item_sky(RtItemLight own, float3 held, float3 sky, float open_) {
    const float3 luma = float3(0.2126f, 0.7152f, 0.0722f);
    const float sky_luma = dot(max(sky, 0.0f), luma);
    const float3 more = g_sun_curve[1].w > 0.0f ? max(own.sky * g_sun_curve[1].w - sky_luma, 0.0f) : max(own.sky - 1.0f, 0.0f) * sky_luma;
    const float3 extra = sky_luma > 1e-6f ? rt_frame_ambient(sky) * (more / sky_luma) : float3(0.0f, 0.0f, 0.0f);
    return held * min(own.sky, 1.0f) + extra * open_;
}
ByteAddressBuffer g_sets : register(t2);   // a light set's fill and lights (rt_glue.cpp rt_set_fills, kRtSetFloats)
// A set's entry: its fill (32 bytes); the count of its lights (a word, then three unused); its first kSetLightsMost
// lights, kSetLightBytes each in the raster's four rows (program.hlsli one_light_term), in the eye's space.
static const uint kSetFillBytes = 32u, kSetLightsMost = 16u, kSetLightBytes = 64u;
static const uint kSetBytes = kSetFillBytes + 16u + kSetLightsMost * kSetLightBytes;

// Item word 1 bit 25 (rt_glue.cpp kRtItemFill): its material's colour channel sums its light set's fill (light 1). Its
// light set from 1 in bits 8-24.
static const uint kItemFill = 1u << 25u;
// The fill's light on a face of the item at `at` whose shading normal is `n` (the eye's space), in linear light, as the
// raster sums it (program.hlsli light_term): the ambient A and the fill F by n.l in the display's encoding, clamped at
// white, lin(sat(A + F n.l)) - lin(A) over the ambient the sky gives already. A its own (the frame's A by its own share,
// rt_item_light). Unshadowed, as the game's: the near field's openness takes it where the caller has it. None where the
// item does not sum the fill, its set has none, or the frame's ambient is not known.
// The way toward a set's light (g_sets: its place in the eye's space, rt_glue.cpp rt_set_fills) from the place `from`
// (the eye's space), as the raster lights a vertex: from the vertex to the light. None where the two meet.
float3 rt_set_toward(float3 light, float3 from) {
    const float3 d = light - from;
    const float l = length(d);
    return l > 1e-3f && rt_is_finite(d) ? d / l : float3(0.0f, 0.0f, 0.0f);
}
// Where a lit alpha channel is lit (rt_program_colour_over), as GX lights it: per vertex, the clamped result taken
// across the triangle. The corners of the hit's triangle (their places in the eye's space and their normals, unit, as
// program.hlsli lit_normal turns them), the hit's weights among them, and the draw's light set from 1 (item word 1 bits
// 8-24; 0 none). Lit at the pixel alone, a large floor's channel read saturated where the game's corners give less: the
// Observatory's floor at 0 Grand Stars (StoneWallMat_v, its ALPHA0 by a light at the eye) read 0.996 where the game's
// reads 0.957, and its grey (1.4 (1 - RASA)) a tenth of the game's (RTQA-021).
struct RtLitPlace {
    float3 corner_at[3];
    float3 corner_n[3];
    float3 weight;
    uint set;
};
// A place with no triangle: the point and its normal as the three corners, the first weighed whole.
RtLitPlace rt_lit_place(uint item_at, float3 at, float3 n) {
    RtLitPlace place;
    const float3 unit = dot(n, n) > 0.0f ? normalize(n) : float3(0.0f, 0.0f, 1.0f);
    [unroll] for (uint c = 0u; c < 3u; ++c) {
        place.corner_at[c] = at;
        place.corner_n[c] = unit;
    }
    place.weight = float3(1.0f, 0.0f, 0.0f);
    place.set = g_items.Load(item_at + 4u) >> 8u & 0x1FFFFu;
    return place;
}
// The triangle's corners (eye space), their normals as the rows turn them, and the hit's weights among the corners.
RtLitPlace rt_lit_corners(uint item_at, float3 place[3], float3 normal[3], float3 weights) {
    RtLitPlace lit;
    [unroll] for (uint c = 0u; c < 3u; ++c) {
        lit.corner_at[c] = place[c];
        lit.corner_n[c] = dot(normal[c], normal[c]) > 0.0f ? normalize(normal[c]) : normal[c];
    }
    const float3 held = saturate(weights);
    lit.weight = held / max(held.x + held.y + held.z, 1e-6f);
    lit.set = g_items.Load(item_at + 4u) >> 8u & 0x1FFFFu;
    return lit;
}
// Light n of set `set` (from 1) on a lit channel, its alpha in 0-255 units: program.hlsli one_light_term, the raster's
// own, on the set's rows (g_sets), at the place and unit normal `nrm` in the eye's space; attenuation 1 specular,
// 2 none, 3 spot, diffuse 0 none, 1 signed, 2 clamped.
float rt_set_light_alpha(uint set, uint n, uint atten, uint diffuse, float3 pos, float3 nrm) {
    const uint base = (set - 1u) * kSetBytes + kSetFillBytes;
    if (n >= min(g_sets.Load(base), kSetLightsMost)) {
        return 0.0f;
    }
    const uint at = base + 16u + n * kSetLightBytes;
    const float4 lcol = asfloat(g_sets.Load4(at)), le1 = asfloat(g_sets.Load4(at + 16u)), le2 = asfloat(g_sets.Load4(at + 32u)),
                 le3 = asfloat(g_sets.Load4(at + 48u));
    const float3 lpos = float3(le2.z, le2.w, le3.x);
    const float3 ldvec = float3(le3.y, le3.z, le3.w);
    const float3 cos_a = le1.xyz;
    const float3 dist_a = float3(le1.w, le2.x, le2.y);
    const float3 delta = lpos - pos;
    const float dd = dot(delta, delta);
    float3 ldir = dd > 0.0f ? delta * rsqrt(dd) : nrm;
    float attn = 1.0f;
    if (atten == 1u) {
        attn = dot(nrm, ldir) >= 0.0f ? min(max(0.0f, dot(nrm, ldvec)), 1.0e18f) : 0.0f;
        const float dad = dot(dist_a, dist_a);
        const float3 dist_attn = diffuse == 0u ? dist_a : (dad > 0.0f ? dist_a * rsqrt(dad) : dist_a);
        const float denom = dot(dist_attn, float3(1.0f, attn, attn * attn));
        attn = denom != 0.0f ? max(0.0f, dot(cos_a, float3(1.0f, attn, attn * attn))) / denom : 0.0f;
    } else if (atten == 3u) {
        const float dist = min(sqrt(dd), 1.0e18f);
        const float dist2 = min(dd, 1.0e36f);
        ldir = dist > 0.0f ? delta / dist : nrm;
        attn = min(max(0.0f, dot(ldir, ldvec)), 1.0e18f);
        const float denom = dot(dist_a, float3(1.0f, dist, dist2));
        attn = denom != 0.0f ? max(0.0f, cos_a.x + cos_a.y * attn + cos_a.z * attn * attn) / denom : 0.0f;
    }
    const float facing = diffuse == 1u ? dot(ldir, nrm) : diffuse == 2u ? max(0.0f, dot(ldir, nrm)) : 1.0f;
    return attn * facing * lcol.a;
}
// What a lit alpha channel's lights (`mask`, bit n light n) give it at the place, 0-1 as GX sums them before the
// ambient (light 4 with the more point lights, program.hlsli light_term).
float rt_set_alpha(uint set, uint mask, uint atten, uint diffuse, float3 pos, float3 nrm) {
    float sum = 0.0f;
    [loop] for (uint n = 0u; n < 8u; ++n) {
        if ((mask >> n & 1u) == 0u) {
            continue;
        }
        sum += rt_set_light_alpha(set, n, atten, diffuse, pos, nrm);
        if (n == 4u) {
            [loop] for (uint m = 8u; m < kSetLightsMost; ++m) {
                sum += rt_set_light_alpha(set, m, atten, diffuse, pos, nrm);
            }
        }
    }
    return sum / 255.0f;
}
float3 rt_fill_light(uint at, float3 n, float3 from, RtItemLight own) {
    const uint flags = g_items.Load(at + 4u);
    const uint set = flags >> 8u & 0x1FFFFu;
    // Not a character's: its fill is its rig's light by the camera (light 1), unshadowed (Toy Time's Mario lit whole
    // in the shade).
    if ((flags & kItemFill) == 0u || (flags & kItemSetCharacter) != 0u || set == 0u || g_sun_curve[0].w == 0.0f) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float4 toward = asfloat(g_sets.Load4((set - 1u) * kSetBytes));
    if (toward.w == 0.0f) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float3 fill = max(asfloat(g_sets.Load4((set - 1u) * kSetBytes + 16u)).rgb, 0.0f);
    const float3 shade = pow(max(saturate(g_sun_curve[0].rgb), 1e-6f), 2.2f) * own.sky;
    const float3 a = pow(max(shade, 1e-9f), 1.0f / 2.2f);
    const float facing = saturate(dot(n, rt_set_toward(toward.xyz, from)));
    return max(pow(max(saturate(a + fill * facing), 1e-6f), 2.2f) - min(shade, 1.0f), 0.0f);
}
// The least sky and bounce light a surface the eye sees takes (rt_apply.hlsl): the art's fill (g_sun_curve[1].w, the
// frame's ambient share in linear light) by its own ambient's ratio, in the frame's ambient hue; the near field's
// openness takes it where the caller has it. The traced light a face turned from the sun takes is what it sees of the
// sky picture: in space that is the star field, and Ghostly's tower, the Galaxy Reactor's walls and stone and the fire
// rings' cores traced near black (0.02 of light where the art's fill is 0.09) though the game shows them in its ambient
// and the owner's order keeps dark and space stages lit. On a day stage the sky gives more than this (Good Egg's shade
// is its blue sky's), so there it changes nothing.
float3 rt_fill_floor(RtItemLight own, float3 sky) {
    const float sky_luma = dot(max(sky, 0.0f), float3(0.2126f, 0.7152f, 0.0722f));
    if (!(g_sun_curve[1].w > 0.0f) || !(sky_luma > 1e-6f)) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    return rt_frame_ambient(sky) * (own.sky * (g_sun_curve[1].w / sky_luma));
}
ByteAddressBuffer g_drops : register(t3);  // the emitters (48 bytes each, from g_glow.x) and the reservoirs' remap (g_kept.x)
ByteAddressBuffer g_tiles : register(t4);  // the emitters' tiles (two uints a tile: first entry, how many) and entries
Texture2D<float> g_depth_map : register(t5);
Texture2D<uint2> g_item_map : register(t6);  // the pixel's item, from 1, and its triangle
// The clear layer's sun visibility as it is shown (rt_transmit.hlsl, rt_clear.hlsl): the sun pass's second layer is its
// raw ray a pixel (rt_sun.hlsl: a point of the disc each, no filter and no history on that layer), which over water
// and falls drew a salt-and-pepper of lit and shadowed pixels across every penumbra (the piers' and the island's
// shadows on Beach Bowl's lagoon, on its bed seen through it and in the sun's glint). Averaged over the penumbra's own
// width on the screen (the caster's distance, the raw image's a, times the disc's tangent: rt_sun.hlsl), its taps
// kSunSoftTaps a side at least a pixel apart, weighed by a Gaussian over that width, of the pixel's own item and
// on the pixel's own plane within kSunSoftDepth (an edge keeps its side). Where no caster stood near, the pixel's
// own value, sharp.
static const int kSunSoftTaps = 3;          // -3 to 3: 49 taps
static const int kSunSoftSeek = 2, kSunSoftSeekStep = 4;  // the caster sought on 25 taps 4 pixels apart
static const float kSunSoftDepth = 0.02f;   // the share of the eye distance a tap may differ by
float3 rt_sun_soft(Texture2D<float4> raw, Texture2D<float4> guide, int2 p) {
    const float4 centre = raw.Load(int3(p, 0));
    const float away = guide.Load(int3(p, 0)).r;
    if (!(away > 0.0f)) {
        return centre.rgb;
    }
    uint width, height;
    raw.GetDimensions(width, height);
    const int2 last = int2(width - 1u, height - 1u);
    const uint item = g_item_map.Load(int3(p, 0)).x;
    // The surface's own plane on the screen: 1 / distance runs linearly across a plane, so a tap on the same surface
    // is one whose 1 / distance this slope foresees (a flat test of distance threw away most taps of a sea seen low,
    // whose distance changes fast up the screen). Each slope is the gentler side's, so a near edge does not bend it.
    const float inv = 1.0f / away;
    float2 slope;
    {
        const float l = 1.0f / max(guide.Load(int3(clamp(p - int2(1, 0), int2(0, 0), last), 0)).r, 1e-4f) - inv;
        const float r = 1.0f / max(guide.Load(int3(clamp(p + int2(1, 0), int2(0, 0), last), 0)).r, 1e-4f) - inv;
        const float u = 1.0f / max(guide.Load(int3(clamp(p - int2(0, 1), int2(0, 0), last), 0)).r, 1e-4f) - inv;
        const float d = 1.0f / max(guide.Load(int3(clamp(p + int2(0, 1), int2(0, 0), last), 0)).r, 1e-4f) - inv;
        slope = float2(abs(l) < abs(r) ? -l : r, abs(u) < abs(d) ? -u : d);
    }
    // The nearest caster around: a lit pixel inside a penumbra holds no caster of its own (its ray reached the sun),
    // so the width is read from the shadowed taps about it (NVIDIA's SIGMA reads it per tile the same way). None near:
    // no edge here, V is whole.
    float caster = centre.a < kNoOccluder * 0.5f ? centre.a : kNoOccluder;
    [loop] for (int sy = -kSunSoftSeek; sy <= kSunSoftSeek; ++sy) {
        [loop] for (int sx = -kSunSoftSeek; sx <= kSunSoftSeek; ++sx) {
            const int2 q = clamp(p + int2(sx, sy) * kSunSoftSeekStep, int2(0, 0), last);
            const float a = raw.Load(int3(q, 0)).a;
            if (a < caster && g_item_map.Load(int3(q, 0)).x == item) {
                caster = a;
            }
        }
    }
    if (!(caster < kNoOccluder * 0.5f)) {
        return centre.rgb;
    }
    const float penumbra = 2.0f * g_sun.w * caster / max(away * abs(g_ray.x), 1e-4f);  // pixels
    const float step_ = clamp(penumbra / float(2 * kSunSoftTaps), 1.0f, 6.0f);
    const float sigma2 = max(0.25f * penumbra * penumbra, 1.0f);
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    float weight = 0.0f;
    [loop] for (int y = -kSunSoftTaps; y <= kSunSoftTaps; ++y) {
        [loop] for (int x = -kSunSoftTaps; x <= kSunSoftTaps; ++x) {
            const int2 q = clamp(p + int2(round(float2(x, y) * step_)), int2(0, 0), last);
            const float2 off = float2(q - p);
            const float foreseen = inv + dot(off, slope);
            const float tap = guide.Load(int3(q, 0)).r;
            if (g_item_map.Load(int3(q, 0)).x != item || !(tap > 0.0f) || abs(1.0f / tap - foreseen) > kSunSoftDepth * inv) {
                continue;
            }
            const float w = exp(-0.5f * dot(off, off) / sigma2);
            sum += w * raw.Load(int3(q, 0)).rgb;
            weight += w;
        }
    }
    return weight > 0.0f ? sum / weight : centre.rgb;
}
// The mesh memory: the arenas the frame's meshes lie in, and the frame's rows (six a matrix: three of its place, three
// of its normal).
ByteAddressBuffer g_arena0 : register(t21);
ByteAddressBuffer g_arena1 : register(t22);
ByteAddressBuffer g_arena2 : register(t23);
ByteAddressBuffer g_arena3 : register(t24);
ByteAddressBuffer g_arena4 : register(t25);
ByteAddressBuffer g_arena5 : register(t26);
ByteAddressBuffer g_arena6 : register(t27);
ByteAddressBuffer g_arena7 : register(t28);
ByteAddressBuffer g_rows : register(t29);
// An item's mesh slot (item word 2): 0 to 7 the arenas, 8 the rows buffer (code-drawn water's meshes are made in the
// matrix ring, rt_walk.cpp rt_scene), kMeshNone and over no mesh.
static const uint kMeshNone = 9u;
// Every texture of the renderer's, by the numbers the draws' programs use, and one sampler (linear, repeating).
Texture2D<float4> g_textures[] : register(t0, space1);
SamplerState g_wrap : register(s0);
#include "rt_counters.hlsli"
// The sun's occluder bins after the counters (rt_backend.h kOccluderBins; g_more.z bit 15, rt_dev sun_occluders): a sun
// ray's blocker by its item's index, the second layer's water first, then every other surface. The last six bins of
// each run: kOccluderLayerTwo a second layer pixel the pass takes, kOccluderNoSurface one of them it leaves at 1 (no
// surface in the guide, or no traced sun), kOccluderReached the ray reached the sun (blended things on it letting 5% or more through),
// kOccluderTurned the surface turned from the sun (no ray), kOccluderBlended no solid blocker but the blended things on
// the ray let through under 5%, kOccluderPast an item past the bins.
static const uint kOccluderFirst = 64u, kOccluderBins = 4096u;
// The census of items (g_more.z bit 20, rt_walk.h kRtCountItems; rt_apply.hlsl): three words an item from the bins'
// first, the rows they hold.
static const uint kRtCountItems = 1u << 20u;
// An area light reaches past kIndirectReach (rt_walk.h kRtFarGlow): gathered rays look on for it (rt_indirect.hlsl).
static const uint kRtFarGlow = 1u << 21u;
static const uint kRtItemCensusRows = 2u * kOccluderBins / 3u;
static const uint kOccluderLayerTwo = kOccluderBins - 6u, kOccluderNoSurface = kOccluderBins - 5u;
static const uint kOccluderReached = kOccluderBins - 4u, kOccluderTurned = kOccluderBins - 3u;
static const uint kOccluderBlended = kOccluderBins - 2u, kOccluderPast = kOccluderBins - 1u;
// rt_dev sun_occluders 2 (g_more.z bit 17): the second layer's pixels binned by their own item instead.
void rt_count_layer_item(bool water, uint item) {
    if ((g_more.z & 131072u) != 0u) {
        InterlockedAdd(g_counters[kOccluderFirst + (water ? 0u : kOccluderBins) + min(item, kOccluderPast)], 1u);
    }
}
void rt_count_occluder(bool water, uint bin) {
    if ((g_more.z & 32768u) != 0u) {
        InterlockedAdd(g_counters[kOccluderFirst + (water ? 0u : kOccluderBins) + min(bin, kOccluderPast)], 1u);
    }
}

static const float3 kLuminance = float3(0.2126f, 0.7152f, 0.0722f);
// sRGB's decode (the pictures the programs read are linear). Unclamped above 1, as traced_lin.
float3 rt_lin(float3 c) {
    c = max(c, 0.0f);
    return lerp(pow((c + 0.055f) / 1.055f, 2.4f), c / 12.92f, step(c, 0.04045f));
}

// What multiplies the vertex's colour on a hit record's base: the cooker read the material with the vertex's colour mid
// grey (hit_record.rs raster_colour) and undoes only the colour map's grey (`read`: twice where a stage samples a
// colour map, once where none does), so the vertex's grey is undone here, map or none. Both the hit (rt_hit_read) and
// the surface (rt_surface.hlsl S.base).
static const float kVertexGrey = 2.0f;

// sRGB's encode, unclamped above 1 (rt_lin's inverse).
float3 rt_enc(float3 c) {
    c = max(c, 0.0f);
    return lerp(1.055f * pow(c, 1.0f / 2.4f) - 0.055f, c * 12.92f, step(c, 0.0031308f));
}

// What the game's alpha blend makes of a colour `over` laid at `a` on `under` (both in linear light): the GPU blends
// the values the frame holds, which are the display's encoding, so under's encoded value is kept by `keep` (1 - a; a
// sea's tint of it besides) and over's encoded value added by `a`. Mixed in linear light a sheet at 0.435 showed 0.69
// of its own colour over a dark bed: SkullShark's water globe hid the planet inside it, where the game shows it.
float3 rt_blend_shown(float3 under, float3 keep, float3 over, float a) {
    return rt_lin(rt_enc(under) * keep + a * rt_enc(over));
}

// A de-baking gain word (RTGN, debake.rs encode): a signed log2 byte a channel, red low, kRtGainSteps an octave;
// a gain of linear light. 0: 1.
static const float kRtGainSteps = 63.0f;  // debake.rs GAIN_STEPS
float3 rt_gain(uint word) {
    const int3 steps = int3(word << 24u, word << 16u, word << 8u) >> 24;
    return exp2(float3(steps) / kRtGainSteps);
}

// An encoded colour with the light painted into it taken out: its linear light by the gain, held under 1 by its
// largest channel (its hue kept), encoded again.
float3 rt_gained(float3 c, float3 gain) {
    const float3 l = rt_lin(c) * gain;
    return rt_enc(l / max(max(max(l.r, l.g), l.b), 1.0f));
}

// A ray cone's width (Akenine-Moller et al., ray cones): where the ray starts, the eye's own cone (a pixel's angle,
// |g_ray.x|, times the start's distance from the eye: what a pixel covers there), then `spread` a unit of the way.
float rt_cone_width(float3 origin, float far_, float spread) {
    return max(length(origin) * abs(g_ray.x) + far_ * spread, 1e-4f);
}

float rt_unit(uint seed) {
    return float(seed & 0xFFFFFFu) / 16777216.0f;
}

// The pixel lies in the scene's viewport.
bool in_viewport(float2 centre) {
    return centre.x >= g_viewport.x && centre.y >= g_viewport.y && centre.x < g_viewport.x + g_viewport.z &&
           centre.y < g_viewport.y + g_viewport.w;
}

// The eye-space place of a pixel of the depth map, or z = 0 where there is none.
float3 place_at(int2 pixel) {
    const float depth = g_depth_map.Load(int3(pixel, 0));
    if (rt_far(g_depth, depth)) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    return rt_eye_ray(g_ray, float2(pixel) + 0.5f) * -rt_eye_z(g_depth, depth);
}

uint3 arena_words(uint arena, uint at) {
    switch (arena) {
    case 0u: return g_arena0.Load3(at);
    case 1u: return g_arena1.Load3(at);
    case 2u: return g_arena2.Load3(at);
    case 3u: return g_arena3.Load3(at);
    case 4u: return g_arena4.Load3(at);
    case 5u: return g_arena5.Load3(at);
    case 6u: return g_arena6.Load3(at);
    case 7u: return g_arena7.Load3(at);
    default: return g_rows.Load3(at);
    }
}

uint arena_word(uint arena, uint at) {
    switch (arena) {
    case 0u: return g_arena0.Load(at);
    case 1u: return g_arena1.Load(at);
    case 2u: return g_arena2.Load(at);
    case 3u: return g_arena3.Load(at);
    case 4u: return g_arena4.Load(at);
    case 5u: return g_arena5.Load(at);
    case 6u: return g_arena6.Load(at);
    case 7u: return g_arena7.Load(at);
    default: return g_rows.Load(at);
    }
}

uint mesh_at(uint n) {
    return n < 4u ? g_mesh_at[0][n] : n < 8u ? g_mesh_at[1][n - 4u] : g_mesh_at[2][n - 8u];
}

uint4 arena_words4(uint arena, uint at) {
    switch (arena) {
    case 0u: return g_arena0.Load4(at);
    case 1u: return g_arena1.Load4(at);
    case 2u: return g_arena2.Load4(at);
    case 3u: return g_arena3.Load4(at);
    case 4u: return g_arena4.Load4(at);
    case 5u: return g_arena5.Load4(at);
    case 6u: return g_arena6.Load4(at);
    case 7u: return g_arena7.Load4(at);
    default: return g_rows.Load4(at);
    }
}

// A game material's colour program (rt_measure.rs program; item word 18: its first word from the mesh's arena start,
// kRtProgramFlag set where it has one): its stages run on the map's sample at the hit and the vertex's colour under
// full light, as material_marks.rs evaluate and the generated programs combine them, so a ray meets the colour the game
// draws where one colour by the map and the vertex has none (a stage that blends by the vertex colour, adds a register
// or stretches its result: the Dusty Dune sands). Maps the hit does not sample are their means.
static const uint kRtProgramFlag = 1u << 28u;
static const uint kRtProgramHeadWords = 28u;  // rt_measure.rs RTMT_PROGRAM_HEAD_BYTES / 4
static const uint kRtProgramStageWords = 5u;  // RTMT_STAGE_BYTES / 4
// A stage's first word, bit 18 (rt_measure.rs RTMT_STAGE_SAME_COORD): it reads another map than the colour map through
// the colour map's coordinate, which the hit samples (rt_program_colour's `maps`) rather than taking its mean.
static const uint kRtStageSameCoord = 1u << 18u;
// A stage's first word, bit 19 (rt_measure.rs RTMT_STAGE_OTHER_COORD): it reads its map through the program's other
// coordinate (the mesh's first by another matrix: rt_other_coordinate), which the hit gives where the draw has its rows.
static const uint kRtStageOtherCoord = 1u << 19u;
// A program map's word (rt_glue.cpp rt_program_maps): its texture below bit 20; bit 31 for levels drawn by hand (the
// renderer's SamplerFrameBias::lines: each level its own picture, the level the picture), with bits 20-29 the level
// bias the raster adds (its own and the frame's lines over the game's), 32 steps a level about 512. Such a map read
// through the hit's coordinate (kRtStageSameCoord: the cook marks a map whose every level is one value, as Beach Bowl's
// TransparencyMM, through any coordinate from the same source) takes that bias at the hit's level: the shallows clear
// near and turquoise further. One drawn by hand through another coordinate keeps its mean: read through the colour
// map's coordinate, Honeyhive's and Reverse's falls showed their streaks at the wrong scale, a speckle of white.
static const uint kRtMapLevels = 1u << 31u, kRtMapIndex = (1u << 20u) - 1u;
// On rt_program_colour_over's env_texture (outside kRtMapIndex): its painted reflection's stage, where it adds over
// the colour before it, is read with no light, its map where the game reads it (rt_env_added_out, rt_env_added_mean).
static const uint kRtEnvAddedOut = 1u << 20u;
float rt_map_level_bias(uint word) {
    return float(word >> 20u & 1023u) / 32.0f - 16.0f;
}
static const float kRtFraction[8] = {1.0f, 223.0f / 255.0f, 191.0f / 255.0f, 159.0f / 255.0f, 128.0f / 255.0f, 96.0f / 255.0f,
                                     64.0f / 255.0f, 32.0f / 255.0f};

float4 rt_rgba8(uint w) {
    return float4(float(w & 255u), float(w >> 8u & 255u), float(w >> 16u & 255u), float(w >> 24u)) / 255.0f;
}

// A channel order (a byte a channel: which channel it takes).
float4 rt_swapped(float4 v, uint table) {
    return float4(v[table & 3u], v[table >> 8u & 3u], v[table >> 16u & 3u], v[table >> 24u & 3u]);
}

// A register read as an operand: its low 8 bits (programs.rs operand; a value in 0 to 1 is unchanged).
float4 rt_low8(float4 x) {
    return x - floor(x * (255.0f / 256.0f)) * (256.0f / 255.0f);
}

// Colour channel `code` as the rasteriser hands it over under full light (material_marks.rs raster_colour, hit_record.rs):
// the material colour (the register, or the vertex's), by the ambient alone where the channel is on and sums no light.
float4 rt_program_raster(uint code, uint channels, uint bits, float4 material[2], float4 ambient[2], float4 vertex, float2 light_alpha) {
    const uint n = (code == 0u || code == 4u) ? 0u : (code == 1u || code == 5u) ? 1u : 2u;
    if (n == 2u) {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    if (n >= channels) {
        return float4(1.0f, 1.0f, 1.0f, 1.0f);
    }
    const uint colour = bits >> (8u * n) & 15u, alpha = bits >> (8u * n + 4u) & 15u;
    float4 out_;
    out_.rgb = (colour & 2u) != 0u ? vertex.rgb : material[n].rgb;
    if ((colour & 5u) == 1u) {
        out_.rgb *= ambient[n].rgb;
    }
    // A lit alpha channel as GX lights it: its ambient's alpha, and where it sums lights (bit 4) theirs too, each light
    // of its mask by its own colour's alpha, its facing and attenuation at each corner of the hit's triangle
    // (`light_alpha` n: rt_set_alpha with the ambient, clamped, by the hit's weights; 1 where the draw or the cook gives
    // none, as under full light). Mario's and the Toy Time's lights carry alpha 255, so their lit
    // alpha is whole; Skull Shark's lip's carry none, so its channel reads its ambient alone (0.5), and its rim (BigCalamOp:
    // 2 (TEXA (1 - RASA) + RASA / 4 - 0.35), x 2 again) lifts it as the game draws it. By the ambient alone for every lit
    // alpha (the lights' left out) Mario and Toy Time's toys fell to the record's flat colour, washed out to white.
    // `light_alpha` n is the channel's whole value, its ambient's alpha with them, clamped at each corner as GX clamps it
    // at each vertex.
    out_.a = (alpha & 2u) != 0u ? vertex.a : material[n].a;
    if ((alpha & 1u) != 0u) {
        out_.a *= (alpha & 4u) != 0u ? light_alpha[n] : ambient[n].a;
    }
    return out_;
}

float3 rt_program_input(uint sel, bool operand, float4 reg[4], float4 t, float4 ras, float3 k) {
    sel &= 15u;
    if (sel < 8u) {
        const float4 r = operand ? rt_low8(reg[sel >> 1u]) : reg[sel >> 1u];
        return (sel & 1u) != 0u ? r.aaa : r.rgb;
    }
    switch (sel) {
    case 8u: return t.rgb;
    case 9u: return t.aaa;
    case 10u: return ras.rgb;
    case 11u: return ras.aaa;
    case 12u: return float3(1.0f, 1.0f, 1.0f);
    case 13u: return float3(128.0f, 128.0f, 128.0f) / 255.0f;
    case 14u: return k;
    default: return float3(0.0f, 0.0f, 0.0f);
    }
}

// Whether a colour input reads the raster's colour or its alpha (rt_program_input 10 and 11).
bool rt_reads_raster(uint sel) {
    return sel == 10u || sel == 11u;
}

float rt_program_alpha_input(uint sel, bool operand, float4 reg[4], float4 t, float4 ras, float k) {
    sel &= 7u;
    if (sel < 4u) {
        return operand ? rt_low8(reg[sel]).a : reg[sel].a;
    }
    return sel == 4u ? t.a : sel == 5u ? ras.a : sel == 6u ? k : 0.0f;
}

// The light a colour register below zero is read under (rt_program_colour): a face half turned to the game's key, under
// its ambient.
static const float kRtProgramShadeLight = 0.55f;
// The most a program's colour passes white by (S.base's alpha: 0.5 + 0.5 / over in eight bits).
static const float kRtOverMost = 4.0f;
// S.base's alpha (rt_surface.hlsl): 0 where only the record's colour is known; else 0.5 + 0.5 / over, over the factor its
// program passed white by (1: none). Above 0.5: the program's own colour is known.
float rt_base_alpha(bool own, float over) {
    return own ? 0.5f + 0.5f / clamp(over, 1.0f, kRtOverMost) : 0.0f;
}

float rt_program_finish(float v, uint bias, uint scale, bool clamp_) {
    const uint b = bias % 3u;
    v += b == 1u ? 128.0f / 255.0f : b == 2u ? -128.0f / 255.0f : 0.0f;
    const uint s = scale & 3u;
    v *= s == 1u ? 2.0f : s == 2u ? 4.0f : s == 3u ? 0.5f : 1.0f;
    return clamp_ ? saturate(v) : v;
}

// Compares of the most significant channel first: channels n - 1 down to 0 (red; green then red; blue, green, red).
bool rt_key_greater(float3 a, float3 b, uint n) {
    [unroll] for (int i = 2; i >= 0; --i) {
        if (uint(i) < n && a[i] != b[i]) {
            return a[i] > b[i];
        }
    }
    return false;
}

bool rt_key_equal(float3 a, float3 b, uint n) {
    bool same = true;
    [unroll] for (uint i = 0u; i < 3u; ++i) {
        same = same && (i >= n || a[i] == b[i]);
    }
    return same;
}

// The values the draw gives the program over its cooked ones (item word 16, rt_glue.cpp rt_program_live): kLiveFlag
// set, its block's byte in the item table: a mask (bit n: value n given), registers C0-C2 (two words each), constants
// 0-3, material colours 0-1, the ambient pair, in the head's encoding.
static const uint kRtLiveFlag = 1u << 31u;

// `at`: the program's first byte in the arena's view; `map` the hit's sample of the map it samples (RGBA), `vertex` the
// vertex's colour (de-lit where its light is taken out); `live` the item's word 16; `maps` the item's word 25 (its maps
// 0-7 among the textures, rt_glue.cpp rt_program_maps; 0 none), `uv` the colour map's coordinate at the hit and `lod`
// its footprint (a map's level: 0.5 log2(lod.x x its texels) + lod.y, at least 0), for a stage that reads another map
// through that coordinate (kRtStageSameCoord: Mario's face's second map, a decal over a body); any other map its mean.
// The colour the game draws, before light, 0 to 1; `over` what its last stage multiplies past white before its clamp
// (1 where none: rt_program_colour_alpha).
// `other`: the program's other coordinate at the hit (rt_other_coordinate: xy the coordinate, z its area a pixel
// covers), z 0 where the hit has none: a stage marked kRtStageOtherCoord reads its map there, else its mean. Reverse's
// fall: its broad columns are map 1's alpha through coordinate 1; by its mean the sheet showed map 0's fine streaks alone,
// a speckle of white over dark rock where the game's falls in broad bands.
// `env_texture`: a map the hit reads by its normal (its painted reflection, sampled `env_sample` as the draw reads it),
// found among the program's maps by its texture; 0xFFFFFFFF none, that map then its mean (black: rt_map_painted).
float3 rt_program_colour_over(uint arena, uint at, float4 map, float4 vertex, uint live, RtLitPlace place, uint maps, float2 uv,
                              float2 lod, float3 other, uint env_texture, float4 env_sample, out float alpha, out float over) {
    const uint4 h0 = arena_words4(arena, at), h5 = arena_words4(arena, at + 80u), h6 = arena_words4(arena, at + 96u);
    uint4 h1 = arena_words4(arena, at + 16u), h2 = arena_words4(arena, at + 32u), h3 = arena_words4(arena, at + 48u),
          h4 = arena_words4(arena, at + 64u);
    if ((live & kRtLiveFlag) != 0u) {
        const uint l_at = g_at.x + (live & ~kRtLiveFlag);
        const uint4 l0 = g_items.Load4(l_at), l1 = g_items.Load4(l_at + 16u), l2 = g_items.Load4(l_at + 32u),
                    l3 = g_items.Load4(l_at + 48u);
        const uint mask = l0.x;
        // Head words 5-18 (h1.y to h4.z) from block words 1-14 (l0.y to l3.z), value by value.
        if ((mask & 1u) != 0u) { h1.y = l0.y; h1.z = l0.z; }
        if ((mask & 2u) != 0u) { h1.w = l0.w; h2.x = l1.x; }
        if ((mask & 4u) != 0u) { h2.y = l1.y; h2.z = l1.z; }
        if ((mask & 8u) != 0u) { h2.w = l1.w; }
        if ((mask & 16u) != 0u) { h3.x = l2.x; }
        if ((mask & 32u) != 0u) { h3.y = l2.y; }
        if ((mask & 64u) != 0u) { h3.z = l2.z; }
        if ((mask & 128u) != 0u) { h3.w = l2.w; }
        if ((mask & 256u) != 0u) { h4.x = l3.x; }
        if ((mask & 512u) != 0u) { h4.y = l3.y; }
        if ((mask & 1024u) != 0u) { h4.z = l3.z; }
    }
    const uint count = min(h0.x & 255u, 16u), slot = h0.x >> 8u & 255u, channels = min(h0.x >> 16u & 3u, 2u);
    const uint swaps[4] = {h0.y, h0.z, h0.w, h1.x};
    // Registers C0-C2 (words 5-10): signed 16 bits a channel.
    const uint regs[6] = {h1.y, h1.z, h1.w, h2.x, h2.y, h2.z};
    float4 reg[4];
    reg[0] = float4(1.0f, 1.0f, 1.0f, 1.0f);
    // Whether a colour channel sums lights (its function's bits 0 and 2, rt_program_raster): only then is the raster's
    // colour a lit one, which a register below zero may be added to (the stages below).
    const bool lit_colour = (h4.w & 5u) == 5u || (channels > 1u && (h4.w >> 8u & 5u) == 5u);
    [unroll] for (uint r = 0u; r < 3u; ++r) {
        const uint lo = regs[r * 2u], hi = regs[r * 2u + 1u];
        reg[r + 1u] = float4(float(int(lo << 16u) >> 16), float(int(lo) >> 16), float(int(hi << 16u) >> 16), float(int(hi) >> 16)) / 255.0f;
    }
    const float4 fixed_colours[4] = {rt_rgba8(h2.w), rt_rgba8(h3.x), rt_rgba8(h3.y), rt_rgba8(h3.z)};
    float4 material[2] = {rt_rgba8(h3.w), rt_rgba8(h4.x)};
    float3 raw = reg[0].rgb;  // the output register's colour before the clamp of the stage that wrote it last
    float3 raw_prev = reg[0].rgb;  // the previous colour as the stages before gave it, past white kept
    bool prev_lit = false;         // whether that colour took the light (a stage on its way read the raster's colour)
    float4 ambient[2] = {rt_rgba8(h4.y), rt_rgba8(h4.z)};
    const uint bits = h4.w;
    // What the draw's lights give each lit alpha channel at the hit (block word 15: ALPHA0's and ALPHA1's light masks,
    // bit 16 given; the channel's light function, head word 19 from bit 16): 1 where the draw, its set or the cook gives
    // none.
    float2 light_alpha = float2(1.0f, 1.0f);
    if ((live & kRtLiveFlag) != 0u && place.set != 0u) {
        const uint lights_word = g_items.Load(g_at.x + (live & ~kRtLiveFlag) + 60u);
        [unroll] for (uint c = 0u; c < 2u; ++c) {
            const uint function = bits >> (16u + 4u * (2u * c + 1u)) & 15u;
            if ((lights_word & 0x10000u) != 0u && function >> 2u != 0u) {
                // Lit and clamped at each corner, then taken across the triangle (program.hlsli: the vertex program
                // sums, the rasteriser interpolates).
                float lit = 0.0f;
                [unroll] for (uint k = 0u; k < 3u; ++k) {
                    if (place.weight[k] > 0.0f) {
                        lit += place.weight[k] * saturate(ambient[c].a + rt_set_alpha(place.set, lights_word >> (8u * c) & 255u, function >> 2u,
                                                                                    function & 3u, place.corner_at[k], place.corner_n[k]));
                    }
                }
                light_alpha[c] = lit;
            }
        }
    }
    const float4 means[8] = {rt_rgba8(h5.x), rt_rgba8(h5.y), rt_rgba8(h5.z), rt_rgba8(h5.w),
                             rt_rgba8(h6.x), rt_rgba8(h6.y), rt_rgba8(h6.z), rt_rgba8(h6.w)};
    [loop] for (uint i = 0u; i < count; ++i) {
        const uint s_at = at + (kRtProgramHeadWords + i * kRtProgramStageWords) * 4u;
        const uint4 s = arena_words4(arena, s_at);
        const uint s4 = arena_word(arena, s_at + 16u);
        const uint map_n = s.x & 255u;
        float4 t = float4(0.0f, 0.0f, 0.0f, 0.0f);
        bool env_stage = false;  // this stage reads the painted reflection's map (env_texture)
        if (map_n != 255u) {
            float4 read = map_n == slot ? map : map_n < 8u ? means[map_n] : float4(0.5f, 0.5f, 0.5f, 1.0f);
            const uint word = map_n != slot && map_n < 8u && maps != 0u ? g_items.Load(g_at.x + maps + map_n * 4u) : 0xFFFFFFFFu;
            const bool levels = word != 0xFFFFFFFFu && (word & kRtMapLevels) != 0u;
            if (word != 0xFFFFFFFFu && env_texture != 0xFFFFFFFFu && (word & kRtMapIndex) == (env_texture & kRtMapIndex)) {
                read = env_sample;
                env_stage = true;
            } else if (word != 0xFFFFFFFFu && (s.x & kRtStageSameCoord) != 0u) {
                const uint texture = word & kRtMapIndex;
                uint map_width, map_height;
                g_textures[NonUniformResourceIndex(texture)].GetDimensions(map_width, map_height);
                // Through the colour map's coordinate, in this map's own size (rt_glue.cpp map_scale): the raster reads
                // a shared coordinate as (uv x its scale map's size) / the map's size, so a map of another size than the
                // colour map's reads it scaled by their ratio.
                float2 scale = float2(1.0f, 1.0f);
                const uint colour_word = slot < 8u ? g_items.Load(g_at.x + maps + slot * 4u) : 0xFFFFFFFFu;
                if (colour_word != 0xFFFFFFFFu && map_width != 0u && map_height != 0u) {
                    uint colour_width, colour_height;
                    g_textures[NonUniformResourceIndex(colour_word & kRtMapIndex)].GetDimensions(colour_width, colour_height);
                    scale = float2(colour_width, colour_height) / float2(map_width, map_height);
                }
                const float level = max(0.5f * log2(max(lod.x * float(map_width) * float(map_height) * scale.x * scale.y, 1e-12f)) + lod.y +
                                            (levels ? rt_map_level_bias(word) : 0.0f),
                                        0.0f);
                read = g_textures[NonUniformResourceIndex(texture)].SampleLevel(g_wrap, uv * scale, level);
            } else if (word != 0xFFFFFFFFu && (s.x & kRtStageOtherCoord) != 0u && other.z > 0.0f) {
                const uint texture = word & kRtMapIndex;
                uint map_width, map_height;
                g_textures[NonUniformResourceIndex(texture)].GetDimensions(map_width, map_height);
                const float level = max(0.5f * log2(max(other.z * float(map_width) * float(map_height), 1e-12f)) + lod.y +
                                            (levels ? rt_map_level_bias(word) : 0.0f),
                                        0.0f);
                read = g_textures[NonUniformResourceIndex(texture)].SampleLevel(g_wrap, other.xy, level);
            }
            t = rt_swapped(read, swaps[s.x >> 20u & 3u]);
        }
        // The painted reflection's stage that adds over the colour before it (kRtEnvAddedOut: the cook's added mark)
        // is a coat: read with no light (the tracer gives it) and its map where the game reads it (env_sample), never
        // the full light's wash. Read under full light the bones' prev + 2 lerp(ras, C1, map) added some 2 over the
        // base (pale blue); left out they lost C1's olive (RTAAA-017).
        const bool added_stage = env_stage && (env_texture & kRtEnvAddedOut) != 0u && i > 0u && (s.z & 255u) == 0u && (s.y >> 24u & 15u) == 0u;
        const float4 ras = added_stage ? float4(0.0f, 0.0f, 0.0f, 0.0f)
                                       : rt_swapped(rt_program_raster(s.x >> 8u & 255u, channels, bits, material, ambient, vertex, light_alpha), swaps[s.x >> 16u & 3u]);
        // The constants: a fraction, a constant colour or one channel of one.
        const uint kc = s.x >> 24u, ka = s.z >> 24u;
        float3 k = float3(0.0f, 0.0f, 0.0f);
        if (kc < 8u) {
            k = kRtFraction[kc].xxx;
        } else if (kc >= 0x0Cu && kc <= 0x0Fu) {
            k = fixed_colours[kc - 0x0Cu].rgb;
        } else if (kc >= 0x10u && kc <= 0x1Fu) {
            k = fixed_colours[(kc - 0x10u) % 4u][(kc - 0x10u) / 4u].xxx;
        }
        const float k_alpha = ka < 8u ? kRtFraction[ka] : (ka >= 0x10u && ka <= 0x1Fu) ? fixed_colours[(ka - 0x10u) % 4u][(ka - 0x10u) / 4u] : 0.0f;
        // Colour.
        const float3 a = rt_program_input(s.y & 255u, true, reg, t, ras, k), b = rt_program_input(s.y >> 8u & 255u, true, reg, t, ras, k);
        float3 c = rt_program_input(s.y >> 16u & 255u, true, reg, t, ras, k);
        // A mix of a shade colour (a register that is not black) and a lit one by COLOR0's light (its weight the lit
        // raster colour): the game shows the shade colour where its light is low, the Goombas' brown over their pale
        // map (KuriboMini: C0 + lerp(C1, map, light)). Under full light the weight was 1 and they read the map's khaki
        // (RTQA-037, OtaKing). Read at kRtProgramShadeLight, as a register below zero added to that light is (below):
        // the colour the art shows under the game's key and ambient, the traced light over it. A black shade end (the
        // penguins' lerp(0, map, light): the light itself) keeps full light.
        if (lit_colour && (s.y >> 16u & 15u) == 10u && (s.y & 15u) < 8u && max(a.r, max(a.g, a.b)) > 1.5f / 255.0f) {
            const uint code = s.x >> 8u & 255u;
            if (code == 0u || code == 4u) {
                c *= kRtProgramShadeLight;
            }
        }
        float3 d = rt_program_input(s.y >> 24u, false, reg, t, ras, k);
        // A colour register below zero added to a lit colour (the penguins' C0 + lerp(C1, map, light): -0.20 red and
        // -0.16 green) darkens that colour by a share that grows as the light falls: the game's colour at light L is
        // C0 + map x L, the traced one albedo x L, so the albedo is map + C0 / L. Read at L = kRtProgramShadeLight, the
        // light a character's face shows under the game's key and ambient, not at 1: by full light the offset took half
        // its share and the penguins' royal blue read periwinkle (RTQA-006). Only the stage that adds it (d) to what the
        // light gives (a, b or c the raster's colour): a register added to a map before the light comes in is the
        // surface's own colour, and scaled it took the Toads' white (2 (C0 + map^2), lit after by lerp(C1, it, light)) to
        // their spots' red (RTQA-010); added to a colour no light changes it goes as it is (the dark room's stone, C0
        // below zero over its unlit vertex colour, fell from 0.94 to 0.27 of white).
        // What the light gave may come in as the previous colour (a, b or c PREV after a stage that read the raster):
        // a register added after the lit stage takes the same share (RTAAA-012, the penguins' navy coats).
        const uint d_sel = s.y >> 24u & 15u;
        const bool abc_prev_lit = prev_lit && ((s.y & 14u) == 0u || (s.y >> 8u & 14u) == 0u || (s.y >> 16u & 14u) == 0u);
        const bool lit_mix = lit_colour && (rt_reads_raster(s.y & 15u) || rt_reads_raster(s.y >> 8u & 15u) || rt_reads_raster(s.y >> 16u & 15u) ||
                                            abc_prev_lit);
        const bool shaded_d = lit_mix && d_sel >= 2u && d_sel < 8u && (d_sel & 1u) == 0u;
        if (shaded_d) {
            d = max(d, 0.0f) + min(d, 0.0f) / kRtProgramShadeLight;
        }
        const uint op = s.z & 255u, bias = s.z >> 8u & 15u, scale = s.z >> 12u & 15u;
        const bool clamp_ = (s.z >> 16u & 1u) != 0u;
        float3 out_;
        float3 unclamped = float3(0.0f, 0.0f, 0.0f);
        if (op <= 1u) {
            const float3 mix = a + (b - a) * c;
            const float3 v = op == 1u ? d - mix : d + mix;
            out_ = float3(rt_program_finish(v.r, bias, scale, clamp_), rt_program_finish(v.g, bias, scale, clamp_),
                          rt_program_finish(v.b, bias, scale, clamp_));
            // The colour past white the stages before gave (raw_prev), carried where this stage takes the previous
            // colour as a colour (a, b or d; its mix factor c as the console reads it): a stage that only passes it on
            // keeps it. Clamped at the stage that doubled it, Rosalina's dress (2 x its map x the light, then a stage
            // that carries the colour) read white under full light in every reflection (RTQA-024).
            const float3 ar = (s.y & 15u) == 0u ? raw_prev : a, br = (s.y >> 8u & 15u) == 0u ? raw_prev : b;
            const float3 dr = d_sel == 0u ? raw_prev : d;
            const float3 mix_raw = ar + (br - ar) * c;
            const float3 vr = op == 1u ? dr - mix_raw : dr + mix_raw;
            unclamped = float3(rt_program_finish(vr.r, bias, scale, false), rt_program_finish(vr.g, bias, scale, false),
                               rt_program_finish(vr.b, bias, scale, false));
        } else {
            const uint group = op & ~1u;
            const uint n = group == 8u ? 1u : group == 10u ? 2u : group == 12u ? 3u : 0u;
            [unroll] for (uint ch = 0u; ch < 3u; ++ch) {
                bool passes;
                if (op >= 14u) {
                    passes = op == 14u ? a[ch] > b[ch] : a[ch] == b[ch];
                } else {
                    passes = (op & 1u) == 0u ? rt_key_greater(a, b, n) : rt_key_equal(a, b, n);
                }
                const float v = d[ch] + (passes ? c[ch] : 0.0f);
                unclamped[ch] = v;
                out_[ch] = clamp_ ? saturate(v) : v;
            }
        }
        // Alpha.
        const float aa = rt_program_alpha_input(s.w & 255u, true, reg, t, ras, k_alpha), ab = rt_program_alpha_input(s.w >> 8u & 255u, true, reg, t, ras, k_alpha),
                    ac = rt_program_alpha_input(s.w >> 16u & 255u, true, reg, t, ras, k_alpha), ad = rt_program_alpha_input(s.w >> 24u, false, reg, t, ras, k_alpha);
        const uint aop = s4 & 255u;
        const bool aclamp = (s4 >> 16u & 1u) != 0u;
        float alpha_out;
        if (aop <= 1u) {
            const float mix = aa + (ab - aa) * ac;
            alpha_out = rt_program_finish(aop == 1u ? ad - mix : ad + mix, s4 >> 8u & 15u, s4 >> 12u & 15u, aclamp);
        } else {
            const float v = ad + (((aop & 1u) == 0u ? aa > ab : aa == ab) ? ac : 0.0f);
            alpha_out = aclamp ? saturate(v) : v;
        }
        // Past white is kept only where the light comes in: a stage that reads the raster's colour, or a previous colour
        // that took it. A stage the light does not reach clamps as the game clamps it, under any light: the Toads' white
        // (2 (C0 + map^2), doubled before the light) was kept past white and its hue taken from there: pink (RTQA-010).
        const bool reads_prev = (s.y & 14u) == 0u || (s.y >> 8u & 14u) == 0u || (s.y >> 16u & 14u) == 0u || (d_sel & 14u) == 0u;
        const bool reads_light = rt_reads_raster(s.y & 15u) || rt_reads_raster(s.y >> 8u & 15u) || rt_reads_raster(s.y >> 16u & 15u) ||
                                 rt_reads_raster(d_sel);
        const bool stage_lit = lit_colour && (reads_light || (reads_prev && prev_lit));
        if (!stage_lit) {
            unclamped = out_;
        }
        reg[s.z >> 20u & 3u].rgb = out_;
        if ((s.z >> 20u & 3u) == 0u) {
            raw = unclamped;
            raw_prev = unclamped;
            prev_lit = stage_lit;
        }
        reg[s4 >> 20u & 3u].a = alpha_out;
    }
    // Past white under full light (a lit channel doubled, the console's light at half: Mario's face is twice his skin's
    // map by the light, a Sea Slide penguin's belly twice its white), its hue kept: scaled by its brightest channel,
    // that factor `over` for the light to multiply again (rt_apply.hlsl: the game's light at half saturates it). The
    // last stage's colour before its clamp: clamped, the penguins' white read white under full light and grey under
    // the traced light; each channel clamped, his peach skin, (1.9, 1.5, 1.2), read white.
    const float3 out_colour = max(raw, 0.0f);
    const float most = max(out_colour.r, max(out_colour.g, out_colour.b));
    alpha = saturate(reg[0].a);
    over = clamp(most, 1.0f, kRtOverMost);
    return most > 1.0f ? out_colour / most : out_colour;
}
// Without the other coordinate (a hit that has only the colour map's): its other maps their means.
float3 rt_program_colour_over(uint arena, uint at, float4 map, float4 vertex, uint live, RtLitPlace place, uint maps, float2 uv,
                              float2 lod, float3 other, out float alpha, out float over) {
    return rt_program_colour_over(arena, at, map, vertex, live, place, maps, uv, lod, other, 0xFFFFFFFFu, float4(0.0f, 0.0f, 0.0f, 0.0f), alpha, over);
}
float3 rt_program_colour_over(uint arena, uint at, float4 map, float4 vertex, uint live, RtLitPlace place, uint maps, float2 uv,
                              float2 lod, out float alpha, out float over) {
    return rt_program_colour_over(arena, at, map, vertex, live, place, maps, uv, lod, float3(0.0f, 0.0f, 0.0f), alpha, over);
}
float3 rt_program_colour_alpha(uint arena, uint at, float4 map, float4 vertex, uint live, RtLitPlace place, uint maps, float2 uv,
                               float2 lod, out float alpha) {
    float over;
    return rt_program_colour_over(arena, at, map, vertex, live, place, maps, uv, lod, alpha, over);
}
// The program's colour alone.
float3 rt_program_colour(uint arena, uint at, float4 map, float4 vertex, uint live, RtLitPlace place, uint maps, float2 uv, float2 lod) {
    float alpha;
    return rt_program_colour_alpha(arena, at, map, vertex, live, place, maps, uv, lod, alpha);
}

// The first byte of the six rows that place vertex `vertex` of a mesh: the item's row, or the matrix the vertex names
// in the mesh's matrix stream (`stream`: its first byte from 1, 0 when one row places the mesh).
uint vertex_rows(uint arena, uint base, uint first_row, uint stream, uint vertex) {
    const uint row = mesh_at(8u) + first_row * 16u;
    return stream == 0u ? row : row + arena_word(arena, base + (stream - 1u) + vertex * 4u) * 96u;
}

// Corner `n`'s vertex of a triangle list with 16-bit indices starting at byte `at` (a load starts on a 4-byte word).
uint index16(uint arena, uint at, uint n) {
    const uint byte_ = at + n * 2u;
    const uint word = arena_words(arena, byte_ & ~3u).x;
    return (byte_ & 2u) != 0u ? word >> 16u : word & 0xFFFFu;
}

// The three vertices of triangle `triangle_` of the item whose words `first`, `second` are.
uint3 triangle_corners(uint4 first, uint4 second, uint triangle_) {
    const uint arena = first.z;
    const uint indices = mesh_at(arena) + second.x;
    if (second.y == 2u) {
        return uint3(index16(arena, indices, triangle_ * 3u), index16(arena, indices, triangle_ * 3u + 1u), index16(arena, indices, triangle_ * 3u + 2u));
    }
    return arena_words(arena, indices + triangle_ * 12u);
}

// A triangle's corners in the eye's space: `first`, `second` the item's words 0-3 and 4-7, `stream` its word 10 (the
// matrix stream). False where the item names no mesh.
bool triangle_corners_eye(uint4 first, uint4 second, uint stream, uint triangle_, out float3 place[3]) {
    place[0] = place[1] = place[2] = float3(0.0f, 0.0f, 0.0f);
    const uint arena = first.z;
    if (arena >= kMeshNone) {
        return false;
    }
    const uint base = mesh_at(arena);
    const uint3 corner = triangle_corners(first, second, triangle_);
    for (uint c = 0u; c < 3u; ++c) {
        const uint row = vertex_rows(arena, base, second.w, stream, corner[c]);
        const float4 r0 = asfloat(g_rows.Load4(row)), r1 = asfloat(g_rows.Load4(row + 16u)), r2 = asfloat(g_rows.Load4(row + 32u));
        const float4 p = float4(asfloat(arena_words(arena, base + second.z + corner[c] * 12u)), 1.0f);
        place[c] = float3(dot(r0, p), dot(r1, p), dot(r2, p));
    }
    return true;
}
// A point's weights among a triangle's corners by the sub-triangles' areas over the whole's (e0 x e1): exact for a long
// sliver, where d00 d11 - d01^2 cancels. (1, 0, 0) for a triangle of no area.
float3 triangle_weights(float3 place[3], float3 p) {
    const float3 e0 = place[1] - place[0], e1 = place[2] - place[0], e2 = p - place[0];
    const float3 across = cross(e0, e1);
    const float whole = dot(across, across);
    if (!(whole > 1e-24f)) {
        return float3(1.0f, 0.0f, 0.0f);
    }
    const float v = dot(cross(e2, e1), across) / whole;
    const float w = dot(cross(e0, e2), across) / whole;
    return float3(1.0f - v - w, v, w);
}
// Where a pixel's lit alpha channels are lit (rt_lit_corners): the corners of triangle `triangle_` of the mesh `first`,
// `second` (item words 0-7), `stream` its matrix stream, with their normals, and `at`'s weights among them; at `at` and
// `n` alone where the item names no mesh.
RtLitPlace rt_lit_triangle(uint item_at, uint4 first, uint4 second, uint stream, uint triangle_, float3 at, float3 n) {
    const uint arena = first.z;
    if (arena >= kMeshNone) {
        return rt_lit_place(item_at, at, n);
    }
    const uint base = mesh_at(arena);
    const uint3 corner = triangle_corners(first, second, triangle_);
    float3 place[3], normal[3];
    for (uint c = 0u; c < 3u; ++c) {
        const uint row = vertex_rows(arena, base, second.w, stream, corner[c]);
        const float4 r0 = asfloat(g_rows.Load4(row)), r1 = asfloat(g_rows.Load4(row + 16u)), r2 = asfloat(g_rows.Load4(row + 32u));
        const float3 n0 = asfloat(g_rows.Load3(row + 48u)), n1 = asfloat(g_rows.Load3(row + 64u)), n2 = asfloat(g_rows.Load3(row + 80u));
        const float4 p = float4(asfloat(arena_words(arena, base + second.z + corner[c] * 12u)), 1.0f);
        place[c] = float3(dot(r0, p), dot(r1, p), dot(r2, p));
        const float3 v = asfloat(arena_words(arena, base + first.w + corner[c] * 24u));
        normal[c] = float3(dot(n0, v), dot(n1, v), dot(n2, v));
    }
    return rt_lit_corners(item_at, place, normal, triangle_weights(place, at));
}
// Whether `p` (eye space, on or near its plane) lies on triangle `triangle_` of item `item` (from 0), its least weight
// at least `edge` (rt_sun.hlsl: a place within the pixel stays on the pixel's own triangle, a thin strip's too).
bool rt_on_triangle(uint item, uint triangle_, float3 p, float edge) {
    const uint at = g_at.x + item * kItemBytes;
    float3 place[3];
    if (triangle_ == 0xFFFFFFFFu || !triangle_corners_eye(g_items.Load4(at), g_items.Load4(at + 16u), g_items.Load(at + 40u), triangle_, place)) {
        return false;
    }
    const float3 weight = triangle_weights(place, p);
    return min(weight.x, min(weight.y, weight.z)) >= edge;
}

// How far behind the opaque depth a clear sheet may stand and still be the clear layer's: a share of the depth (in front of
// the eye), at least a unit (rt_primary_vis.hlsl names it, rt_transmit.hlsl keeps it: one test).
static const float kClearSlack = 0.005f;

// A direction within `spread` (a tangent) of `toward`, by two numbers in 0-1.
float3 within(float3 toward, float spread, float2 noise) {
    const float turn = 6.2831853f * noise.x;
    const float out_ = sqrt(noise.y) * spread;
    const float3 side = normalize(abs(toward.y) < 0.9f ? cross(toward, float3(0.0f, 1.0f, 0.0f)) : cross(toward, float3(1.0f, 0.0f, 0.0f)));
    const float3 up = cross(side, toward);
    return normalize(toward + (side * cos(turn) + up * sin(turn)) * out_);
}

// The coordinate the colour map of the item whose row starts at `at` is read through: the mesh's first coordinate `uv`
// through the two rows its draw moves it by (item word 21's block, words 16-23 under word 3's kCoordBase: rt_glue.cpp
// rt_coordinates), as program.hlsli makes it (float4(uv, 1, 1) by each row): a scrolling fall's streaks, a lava's flow,
// a stretched tile, where the raster draws them. `uv` where the draw moves it by none. `stretch`: the map's area per
// area of the mesh's coordinate (the rows' determinant), for the map's level.
static const uint kCoordEnvironment = 1u, kCoordBase = 2u;
float2 rt_base_coordinate(uint at, float2 uv, out float stretch) {
    stretch = 1.0f;
    const uint block = g_items.Load(at + 84u);
    if (block == 0u || (g_items.Load(block + 12u) & kCoordBase) == 0u) {
        return uv;
    }
    const float4 r0 = asfloat(g_items.Load4(block + 64u)), r1 = asfloat(g_items.Load4(block + 80u));
    const float4 c = float4(uv, 1.0f, 1.0f);
    stretch = max(abs(r0.x * r1.y - r0.y * r1.x), 1e-8f);
    return float2(dot(c, r0), dot(c, r1));
}

// The block's word 3 (rt_glue.cpp rt_coordinates): its colour map is warped (the record's byte 119), its warp map's
// coordinate's rows are words 24-31, its warp matrix's words 32-39.
static const uint kCoordWarp = 4u, kCoordWarpRows = 8u, kCoordWarpMatrix = 16u;
// Word 3's kCoordOtherRows: its program's other coordinate's rows are words 40-47 (rt_glue.cpp rt_coordinates).
static const uint kCoordOtherRows = 32u;
// The program's other coordinate (rt_measure.rs RTMT_PROGRAM_OTHER_SHIFT) at the mesh's first coordinate `uv`, through
// its rows as the draw moves them: xy the coordinate, z the area of it a unit of `uv`'s covers (the rows' determinant;
// the caller scales it by its own area a pixel covers). z 0 where the item has none.
float3 rt_other_coordinate(uint at, float2 uv) {
    const uint block = g_items.Load(at + 84u);
    if (block == 0u || (g_items.Load(block + 12u) & kCoordOtherRows) == 0u) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float4 r0 = asfloat(g_items.Load4(block + 160u)), r1 = asfloat(g_items.Load4(block + 176u));
    const float4 c = float4(uv, 1.0f, 1.0f);
    return float3(dot(c, r0), dot(c, r1), max(abs(r0.x * r1.y - r0.y * r1.x), 1e-8f));
}
// The warp block's first word, bit 24 (rt_measure.rs RTMT_WARP_OWN_COORD): its map read through the mesh's first coordinate.
static const uint kRtWarpOwnCoord = 1u << 24u;
// The colour map's coordinate `coordinate` moved by its warp, as programs.rs draws GX's indirect stage: the warp map
// (the block after its program's stages, rt_measure.rs warp) read at its own coordinate (the mesh's first, `uv`,
// through its rows, scaled down by its order's shift), its alpha, blue and green (0 to 255) less their bias, through
// the warp's matrix (the draw's, else the cooked block's) to texels of the colour map (`size`). Honeyhive's falls
// draw their fine streaks so: the Fall map moved by WaterIndirect. `per_pixel`: the mesh's coordinate's area a pixel
// covers, for the warp map's level; `steps` the footprint's two steps on that coordinate (rt_surface.hlsl map_axes),
// where known, for the level as the raster's sampler takes it (the longer axis in the warp map's texels: by the area
// alone the warp map, its coordinate squeezed one way, was read levels finer than the raster reads it, and its noise
// moved the Fall map in thin lines where the game's moves it in broad ones). `coordinate` as it is where the item has
// no warp.
float2 rt_warp_coordinate(uint at, uint program, float2 uv, float2 coordinate, float2 size, float per_pixel, float4 steps) {
    const uint block = g_items.Load(at + 84u);
    const uint maps = g_items.Load(at + 100u);
    if (block == 0u || maps == 0u || (program & kRtProgramFlag) == 0u) {
        return coordinate;
    }
    const uint coords = g_items.Load(block + 12u);
    if ((coords & kCoordWarp) == 0u) {
        return coordinate;
    }
    const uint arena = program >> 24u & 15u;
    const uint program_at = mesh_at(arena) + (program & 0x00FFFFFFu) * 4u;
    const uint warp_at = program_at + kRtProgramHeadWords * 4u + (arena_words4(arena, program_at).x & 255u) * kRtProgramStageWords * 4u;
    const uint4 w0 = arena_words4(arena, warp_at), w1 = arena_words4(arena, warp_at + 16u);
    // The map's word (rt_program_maps): its texture below kRtMapLevels' flag and bias. Read whole, a warp map drawn with
    // its own levels (the lava's, Melty Molten's and Freezeflame's) named a texture past the table: a device fault.
    const uint word = g_items.Load(g_at.x + maps + (w0.x & 7u) * 4u);
    if (word == 0xFFFFFFFFu) {
        return coordinate;
    }
    const uint texture = word & kRtMapIndex;
    float2 at_map = uv;
    float stretch = 1.0f;
    float2 row_s = float2(1.0f, 0.0f), row_t = float2(0.0f, 1.0f);  // the rows' turn of a step on the coordinate
    // Its coordinate's rows: the draw's matrix, and the scale where the coordinate is shared by maps of other sizes
    // (rt_glue.cpp map_scale); none for the mesh's own coordinate read as it is.
    if ((coords & kCoordWarpRows) != 0u) {
        const float4 r0 = asfloat(g_items.Load4(block + 96u)), r1 = asfloat(g_items.Load4(block + 112u));
        const float4 c = float4(uv, 1.0f, 1.0f);
        at_map = float2(dot(c, r0), dot(c, r1));
        stretch = abs(r0.x * r1.y - r0.y * r1.x);
        row_s = r0.xy;
        row_t = r1.xy;
    } else if ((w0.x & kRtWarpOwnCoord) == 0u) {
        return coordinate;
    }
    const float2 down = float2(exp2(-float(w0.x >> 8u & 15u)), exp2(-float(w0.x >> 12u & 15u)));
    at_map *= down;
    uint map_width, map_height;
    g_textures[NonUniformResourceIndex(texture)].GetDimensions(map_width, map_height);
    const float2 texels = down * float2(map_width, map_height);
    const float2 step1 = float2(dot(row_s, steps.xy), dot(row_t, steps.xy)) * texels;
    const float2 step2 = float2(dot(row_s, steps.zw), dot(row_t, steps.zw)) * texels;
    // With the bias its sampler adds (kRtMapLevels: a warp map read at its first level only, as the falls' are, keeps its
    // noise; filtered to the footprint's level its offsets were one and the streaks ran straight).
    const float level = max((any(steps != 0.0f) ? 0.5f * log2(max(max(dot(step1, step1), dot(step2, step2)), 1e-12f))
                                                : 0.5f * log2(max(per_pixel * stretch * down.x * down.y * float(map_width) * float(map_height), 1.0f))) +
                                ((word & kRtMapLevels) != 0u ? rt_map_level_bias(word) : 0.0f),
                            0.0f);
    const float4 t = g_textures[NonUniformResourceIndex(texture)].SampleLevel(g_wrap, at_map, level);
    const uint bias = w0.x >> 16u & 7u;
    const float3 offsets = float3(t.a, t.b, t.g) * 255.0f - 128.0f * float3(float(bias & 1u), float(bias >> 1u & 1u), float(bias >> 2u & 1u));
    float3 m0 = asfloat(w0.yzw), m1 = asfloat(w1.xyz);
    if ((coords & kCoordWarpMatrix) != 0u) {
        m0 = asfloat(g_items.Load3(block + 128u));
        m1 = asfloat(g_items.Load3(block + 144u));
    }
    const float2 moved = coordinate + float2(dot(m0, offsets), dot(m1, offsets)) / max(size, float2(1.0f, 1.0f));
    return all(isfinite(moved)) ? moved : coordinate;
}

// The alpha of item `item`'s first map where a ray meets its triangle `triangle_` at `where_` (1: no map to read).
float alpha_there(uint item, uint triangle_, float2 where_) {
    const uint at = g_at.x + item * kItemBytes;
    const uint4 first = g_items.Load4(at), second = g_items.Load4(at + 16u);
    const uint map = g_items.Load(at + 32u);
    if (first.z >= kMeshNone || map == 0xFFFFFFFFu) {
        return 1.0f;
    }
    const uint base = mesh_at(first.z);
    const uint3 corner = triangle_corners(first, second, triangle_);
    const float2 c0 = asfloat(arena_words(first.z, base + first.w + corner.x * 24u + 12u).yz);
    const float2 c1 = asfloat(arena_words(first.z, base + first.w + corner.y * 24u + 12u).yz);
    const float2 c2 = asfloat(arena_words(first.z, base + first.w + corner.z * 24u + 12u).yz);
    float stretch;
    const float2 coordinate = rt_base_coordinate(at, c0 * (1.0f - where_.x - where_.y) + c1 * where_.x + c2 * where_.y, stretch);
    return g_textures[NonUniformResourceIndex(map)].SampleLevel(g_wrap, coordinate, 0.0f).a;
}

// Whether the clip areas show a clipped map part's point `at` (the eye's space): the game draws the
// part whole and paints it over where its volumes say (FallOutFieldDraw), so what shows is its points inside some
// volume (g_clip.z 1) or outside every one (2). The volumes' unit shapes: nebula_frame_list.h NEBULA_CLIP_*.
bool clip_shows(float3 at) {
    const float4 p = float4(at, 1.0f);
    bool inside = false;
    for (uint v = 0u; v < g_clip.y && !inside; ++v) {
        const uint base = g_at.x + g_clip.x + v * 64u;
        const float3 u = float3(dot(asfloat(g_items.Load4(base)), p), dot(asfloat(g_items.Load4(base + 16u)), p),
                                dot(asfloat(g_items.Load4(base + 32u)), p));
        const uint shape = g_items.Load(base + 48u);
        if (shape == 0u) {
            inside = dot(u, u) < 1.0f;
        } else if (shape == 1u) {
            inside = all(abs(u) <= 1.0f);
        } else if (shape == 2u) {
            inside = abs(u.x) <= 1.0f && abs(u.z) <= 1.0f && u.y >= 0.0f && u.y <= 2.0f;
        } else {
            const float rate = shape == 3u ? u.y : 1.0f - u.y;
            inside = u.y >= 0.0f && u.y <= 1.0f && u.x * u.x + u.z * u.z < rate * rate;
        }
    }
    return (g_clip.z & 3u) == 2u ? !inside : inside;
}

// Whether an alpha-tested surface is there where a ray meets it: item `item`'s triangle `triangle_`, at `where_`
// among its corners (the second and third's weights), `at_eye` the place met. Its first map's alpha at the vertices'
// first coordinates, against the material's threshold: what the cutout of a leaf, a fence or a flower is drawn by.
// Where the item gives no mesh or no map (a skinned or frame-made mesh), it is not there: a sheet whose holes the
// pass cannot read casts no shadow rather than a solid one (counted). A clipped map part (kItemClipped) is there
// where its clip areas show it (and its map, if it has one and its program alpha-tests, says so).
bool cutout_there(uint item, uint triangle_, float2 where_, float3 at_eye) {
    const uint at = g_at.x + item * kItemBytes;
    const uint4 first = g_items.Load4(at), second = g_items.Load4(at + 16u);
    const uint2 map = g_items.Load2(at + 32u);
    const uint arena = first.z;
    const bool clipped = (first.y & kItemClipped) != 0u;
    if (clipped && !clip_shows(at_eye)) {
        return false;
    }
    if (clipped && (first.y & kItemAlphaTested) == 0u) {
        return true;  // its program discards nothing: its map's alpha is no test of it
    }
    if (arena >= kMeshNone || map.x == 0xFFFFFFFFu) {
        if (clipped) {
            return true;
        }
        rt_count(22u);
        return false;
    }
    const uint base = mesh_at(arena);
    const uint3 corner = triangle_corners(first, second, triangle_);
    // A vertex's colour word and first coordinate: the 12 bytes from its 12th.
    const float2 c0 = asfloat(arena_words(arena, base + first.w + corner.x * 24u + 12u).yz);
    const float2 c1 = asfloat(arena_words(arena, base + first.w + corner.y * 24u + 12u).yz);
    const float2 c2 = asfloat(arena_words(arena, base + first.w + corner.z * 24u + 12u).yz);
    float stretch;
    const float2 coordinate = rt_base_coordinate(at, c0 * (1.0f - where_.x - where_.y) + c1 * where_.x + c2 * where_.y, stretch);
    rt_count(21u);
    return g_textures[NonUniformResourceIndex(map.x)].SampleLevel(g_wrap, coordinate, 0.0f).a >= asfloat(map.y);
}

// A character's own body near the ray's start (set by the caller for one ray, then cleared): a skinned body is traced
// in one pose and form while the draw shows it in its own (the curved or the plain mesh, a pass's pose), a few units
// apart, so a ray leaving the drawn skin starts inside the traced one and meets it at once (Mario read as in shadow
// whole, his cap's top too). Hits on that slot nearer than g_ray_own_reach are passed over; past it the body shadows
// itself (an arm over the chest). Within that reach only the faces a ray leaves the body by (back faces: it started
// inside the traced body) are passed over, and the faces it meets from outside nearer than kCharacterSkinFront: a
// 12-unit hole passed through a whole arm (thinner than that), and a backlit arm shaded nothing of itself.
static uint g_ray_own_slot = 0xFFFFFFFFu;
static float g_ray_own_reach = 0.0f;
static const float kCharacterSkin = 12.0f, kCharacterSkinFront = 3.0f;
// An instance whose caster's drop volume the raster keeps (rt_glue.cpp kRtKindDropKept: a clipped card, a pair no other
// instance takes): the game's shadow is its shadow, so the sun's rays (a shadow ray's mask with the glowing bodies:
// rt_sun.hlsl, rt_shade.hlsli's sun mask; the lamps' leave kMaskGlow out) pass it. One shadow a caster.
static const uint kKindDropKept = kKindCard | kKindClipped;
bool rt_sun_ray(uint mask) {
    return (mask & (kMaskShadowOnly | kMaskGlow)) == (kMaskShadowOnly | kMaskGlow);
}
// The one walk of every ray that wants what it meets (occluder_at_but here, rt_closest in rt_shade.hlsli): the item,
// triangle, the weights of its second and third corners and the distance of the hit it keeps; false where none.
// `cull`: RAY_FLAG_CULL_BACK_FACING_TRIANGLES for a ray that sees what the raster draws (the eye's, rt_primary_vis.hlsl):
// each instance's faces as its draw culls them (rt_scene.cpp: kInstanceNoCull for both, kInstanceFlip by the rows).
bool nearest_on_ray(float3 origin, float3 direction, float reach, uint mask, bool any, uint own, out uint item, out uint triangle_,
                    out float2 where_, out float far_, uint cull = RAY_FLAG_NONE) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0f;
    ray.TMax = reach;
    const bool own_whole = (own != 0xFFFFFFFFu && (own & kOwnWhole) != 0u) || g_ray_own_slot != 0xFFFFFFFFu;
    const uint own_id = own & ~kOwnWhole;
    const uint flags = (own_whole ? RAY_FLAG_FORCE_NON_OPAQUE
                        : (mask & kMaskCutout) != 0u || own != 0xFFFFFFFFu ? RAY_FLAG_NONE : RAY_FLAG_FORCE_OPAQUE) |
                       (any ? RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH : RAY_FLAG_NONE) | cull;
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(g_scene, flags, mask, ray);
    while (query.Proceed()) {
        if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) {
            continue;
        }
        const uint id = query.CandidateInstanceID();
        const uint kind = rt_hit_kind(id);
        if ((kind & kKindDropKept) == kKindDropKept && rt_sun_ray(mask)) {
            continue;  // a caster whose shadow the game draws
        }
        if (own != 0xFFFFFFFFu && rt_hit_item(id) == own_id && ((own & kOwnWhole) != 0u || (kind & kKindCard) != 0u)) {
            continue;  // the billboard's own sun card; its own clump
        }
        if (g_ray_own_slot != 0xFFFFFFFFu && query.CandidateTriangleRayT() < g_ray_own_reach &&
            (!query.CandidateTriangleFrontFace() || query.CandidateTriangleRayT() < kCharacterSkinFront) &&
            g_items.Load(g_at.x + rt_hit_item(id) * kItemBytes) == g_ray_own_slot) {
            continue;  // a character's own body at the ray's start
        }
        if ((kind & kKindCutout) == 0u ||
            cutout_there(rt_hit_item(id), query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics(),
                         ray.Origin + ray.Direction * query.CandidateTriangleRayT())) {
            query.CommitNonOpaqueTriangleHit();
        }
    }
    item = 0u;
    triangle_ = 0u;
    where_ = float2(0.0f, 0.0f);
    far_ = reach;
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
        return false;
    }
    item = rt_hit_item(query.CommittedInstanceID());
    triangle_ = query.CommittedPrimitiveIndex();
    where_ = query.CommittedTriangleBarycentrics();
    far_ = query.CommittedRayT();
    return true;
}

// How far along the ray something of `mask` stands, or -1 where nothing does; `met`: the item of what does (the
// nearest, unless `any` takes the first the walk meets). With kMaskCutout in the mask, alpha-tested surfaces stand
// there where their map says they are.
// `own`: the item whose sun card (kKindCard) the ray passes over, the billboard it starts from (0xFFFFFFFF none);
// with kOwnWhole every triangle of that item, opaque ones too (a clump of leaves, a crown, a cloud).
float occluder_at_but(float3 origin, float3 direction, float reach, uint mask, bool any, uint own, out uint met) {
    uint triangle_;
    float2 where_;
    float far_;
    const bool hit = nearest_on_ray(origin, direction, reach, mask, any, own, met, triangle_, where_, far_);
    rt_count(17u);
    return hit ? far_ : -1.0f;
}

float occluder_at(float3 origin, float3 direction, float reach, uint mask, bool any, out uint met) {
    return occluder_at_but(origin, direction, reach, mask, any, 0xFFFFFFFFu, met);
}

// Water's clear way: green's 1/e way in units, the stage's (rt_stages.tsv water clear, g_look.w; default 1770:
// pure water's 0.0565 per metre at 550 nm with a unit a centimetre, Mario 160 units tall) times kWaterClarity.
// The owner's water is clearer than pure water at that scale (12-08: "more clear than blue", twice): at the
// stage's way alone, and at 2.5 times it, Beach Bowl's shallows read a green veil over their sand.
static const float kWaterClarity = 3.5f;
float rt_water_clear() {
    return (g_look.w > 0.0f ? g_look.w : 1770.0f) * kWaterClarity;
}
static const float kWaterLayer = 2.0f;  // water hits this near one another are one sheet of it drawn twice
// Water's absorption against green's: pure water's red and green (Pope and Fry 1997: 0.340, 0.0565 per metre at 650 and
// 550 nm) and a coastal or reef sea's blue as much as its green (pure water's 0.0092 at 450 nm and the dissolved matter
// of Jerlov's coastal types, which takes blue first), so a long way reads cyan to teal, as the game's seas are, and never
// bluer than them (the owner's rule: clearer, never bluer). By pure water's blue a few metres of it turned a white bed
// royal blue and the open sea navy; at 0.035 Sea Slide's wave still went from the game's cyan to a deep navy and
// Loopdeeloop's green sea blue (RTQA-016). The way is in units of the stage's water clear, green's 1/e way.
static const float3 kWaterAbsorb = float3(0.340f, 0.0565f, 0.0565f) / 0.0565f;
// Water's colour: what its way absorbs, at the stage's share of its hue (g_water.y, rt_stages.tsv water hue). Whole (1): the way's own
// absorption, red taken first, so a white bed under a few metres of clear water reads cyan and deeper water blue (at
// half, red came back halfway toward grey and Beach Bowl's lagoon read a grey violet over its sand).
// A stage whose water the game draws with no absorption (a water ball: Bonefin's arena) takes 0, a grey loss: by the
// sea's hue its bones read sky blue in a cyan light where the game shows them grey-green (RTAAA-017).
float rt_water_hue_share() {
    return saturate(g_water.y);
}
float3 rt_water_hue(float3 c) {
    const float l = dot(c, float3(0.2126f, 0.7152f, 0.0722f));
    return lerp(float3(l, l, l), c, rt_water_hue_share());
}
// What `way` units under water let through of a light's beam (the sun's down to a bed, a lamp's, a shadow ray's): the
// water's absorption alone, its particles scattering the beam forward and keeping it.
float3 rt_water_absorb(float way) {
    return rt_water_hue(exp(-way / rt_water_clear() * kWaterAbsorb));
}
// The particles a body of water holds (sand, a reef's lime, plankton) scatter every colour alike: along the eye's line
// they take a bed's picture away grey, and send the body's own colour back in its place (a lagoon's turquoise over a
// shelf the pure water's absorption alone turned royal blue: green taken six times faster than blue). The way, in
// clear ways, over which they leave 1/e of the bed's picture. At 3 Beach Bowl's lagoon read a milky mint over its
// sand where the owner asks for clear water (12-08).
static const float kWaterScatterWay = 8.0f;
// What `way` units under water let through of a bed's picture to the eye: the absorption and the particles' scatter.
float3 rt_water_view(float way) {
    return rt_water_absorb(way) * exp(-way / (rt_water_clear() * kWaterScatterWay));
}
// What the water itself scatters back over `way` units of it (what it takes from the bed's picture is what it sends
// back in its own colour), as a share of its own colour: 1 - luminance(T); 1 where it has no bed (way infinite).
float rt_water_cover(float way) {
    return 1.0f - dot(rt_water_view(way), float3(0.2126f, 0.7152f, 0.0722f));
}
// The colour every body of water scatters back where it is deep (its scattering colour, as HDRP's water and Unreal's
// single layer water take one with an absorption distance), one for all of them so no two waters meet at a seam: the
// game's own water colour (OceanRing's cWaterColor, 0x76D7FF) in linear light at its whole hue, at luminance
// 0.24. Clear sea water sends back a few percent of the light that enters it (its reflectance under the surface, 0.02
// to 0.05 in the open ocean, more over a pale bed: a lagoon's sand and lime); at 0.3 deep water read as pale paint over
// its bed, hiding what lies under it (Beach Bowl's sunken arch, its shells and weed) and the sky its surface mirrors; at
// 0.12 it read dim and grey beside the sky its surface mirrors, the sum a cobalt where the game's water is turquoise;
// at 0.16 Beach Bowl's open water read 0.24 in linear luminance with its mirrored sky where the game shows 0.35. Its hue
// turquoise, near the game's open water as it shows it (Beach Bowl's: 0.02 : 0.83 : 1 in linear light; red kept a little
// over it): by the art's sky-blue 0x76D7FF the deep water read a royal blue beside the game's.
static const float3 kWaterBody = float3(0.0300f, 0.2960f, 0.3560f);
// The light a body of water scatters at the place `at` of its surface, in light units: the lighting sky and the sun by
// its visibility there `v`, with no facing (water scatters what enters it the same every way: by the surface's n.l a
// ball of water showed its facets), over `way` units of it.
float3 rt_water_scattered(float way, float3 v) {
    return rt_water_cover(way) * kWaterBody * (g_sky_light.rgb + g_sun_light.rgb * v);
}
// The water as a medium the eye is in (g_more.z bit 12). kWaterBody is what a sea sends back up through its surface
// as the game shows it from above (luminance 0.24 of the stage's light); as the haze every way under water, every way
// alike, it laid a milky teal veil over everything past a few metres (Bonefin's ball read teal soup with its fortress
// lost, where the game shows deep clear water). Clear water's particles scatter forward (Petzold's ocean phase function,
// g 0.8 to 0.9; Henyey-Greenstein at kUnderForward stands in for it): little comes back every way (kUnderBackscatter of
// kWaterBody, the sky's light alone), while a beam (the sun's down through the surface, a lamp's, a vent's) lights the
// water along it and glows toward an eye that looks along it: shafts under the surface, a halo about a light. The
// particles' way, kUnderScatterWay clear ways (1/e), is the same water's: what they turn aside of a beam they keep
// going forward, so it takes nothing from what the eye sees through it (rt_water_view's own particles do that).
static const float kUnderBackscatter = 0.3f;
static const float kUnderForward = 0.75f;
static const float kUnderScatterWay = 0.5f;
bool rt_eye_under() {
    return (g_more.z & 4096u) != 0u;
}
float3 rt_under_scattered(float way, float3 v) {
    return rt_water_cover(way) * (kWaterBody * kUnderBackscatter) * (g_sky_light.rgb + g_sun_light.rgb * v);
}
float rt_under_sigma() {
    return 1.0f / (rt_water_clear() * kUnderScatterWay);
}
// Henyey-Greenstein times 4 pi: 1 for light that goes every way alike.
float rt_hg4pi(float cosine, float g) {
    const float d = 1.0f + g * g - 2.0f * g * cosine;
    return (1.0f - g * g) / (d * sqrt(d));
}

// What a clear thing lets through at its own thickness ("everything clear"),
// linear: lerp(white, its art's colour, k), k its record's tint keep (item word 15 bits 0-7: the review's share of its
// art's colour the light through it keeps), else its class's as its index says: crystal (index 1.7 and over) 0.12;
// ice (1.30 to 1.32) 0.15; other glass 0.1 and never under 0.85 luminance. `at`: the item's first byte in g_items.
// A clear thing's index (item word 15 bits 12-19, (ior - 1) x 100; 0: glass's 1.5).
float rt_clear_ior(uint at) {
    const uint ior_bits = g_items.Load(at + 60u) >> 12u & 255u;
    return ior_bits != 0u ? 1.0f + float(ior_bits) / 100.0f : 1.5f;
}
// Falling water (hit_record.rs CLEAR_FALL): a clear sheet at water's own index and roughness, 1.33 and 0.03 (item
// word 15's index bits 33, word 11's roughness byte 8, as code-drawn water's); a bubble's film is 0.02.
bool rt_clear_fall(uint at) {
    return (g_items.Load(at + 60u) >> 12u & 255u) == 33u && (g_items.Load(at + 44u) >> 16u & 255u) == 8u;
}
// A clear thing's optics (item word 23, rt_record.h rt_look_of_record, from RTMT transmission, body and shine): the share
// of its face that is clear (transmission); the share of that its painted body covers, lit as a plain surface (body: 0
// the class's own, all clear: a jewel, a pane; the Ice Basa Basa 0.5, half clear); the gain on its sun's glint (shine,
// 0 to 16: 1 the class's own; a cage's panes 2, whose painted sheen showed against dark space).
struct RtOptics {
    float clear_;
    float body;
    float shine;
};
RtOptics rt_optics(uint at) {
    const uint word = g_items.Load(at + 92u);
    const uint body = word >> 8u & 255u, shine = word >> 16u & 255u;
    RtOptics o;
    o.clear_ = float(word & 255u) / 255.0f;
    o.body = body != 0u ? float(body - 1u) / 254.0f : 0.0f;
    o.shine = shine != 0u ? float(shine - 1u) / 254.0f * 16.0f : 1.0f;
    return o;
}
// Its painted reflection's colour (item word 24, RTMT env_tint, largest channel 1) in linear light, as the draw's stage
// multiplies its reflection map by it; white where the record gives none (bit 24 clear).
float3 rt_env_tint(uint at) {
    const uint word = g_items.Load(at + 96u);
    return (word & 0x1000000u) != 0u ? rt_lin(float3(float(word & 255u), float(word >> 8u & 255u), float(word >> 16u & 255u)) / 255.0f)
                                     : float3(1.0f, 1.0f, 1.0f);
}
// rt_env_tint, and for a draw whose stage multiplies its reflection by the vertex colour (bit 25: rt_record.h
// kRtEnvTintArt) the art's hue at the point too: `art` its colour in linear light (the vertex colour, or the surface's
// colour where that is all the pass has), largest channel 1. Bowser's Star Reactor's green walls and yellow and blue
// tower, by the material's one tint, mirrored a grey teal over their dim art.
float3 rt_env_tint_art(uint at, float3 art) {
    const float3 tint = rt_env_tint(at);
    if ((g_items.Load(at + 96u) & 0x2000000u) == 0u) {
        return tint;
    }
    // The art's hue as far as it carries one (shade_sure_hue): a near-black art's hue taken whole mirrored
    // Freezeflame's stone tower (its traced colour 4 0 6 of 255) solid magenta (RTAAA-019).
    return tint * shade_sure_hue(art);
}
// An eye-space way `n` in the model's own space for the item at `at`: its draw's place rows (word 7) turned back,
// unit length (rt_environment_sample's space 1).
float3 rt_model_dir(uint at, float3 n) {
    const uint row = mesh_at(8u) + g_items.Load(at + 28u) * 16u + (g_items.Load(at + 40u) != 0u ? 48u : 0u);
    const float3x3 m = float3x3(asfloat(g_rows.Load3(row)), asfloat(g_rows.Load3(row + 16u)), asfloat(g_rows.Load3(row + 32u)));
    const float3 e = mul(n, m);
    return dot(e, e) > 1e-12f ? normalize(e) : n;
}
// A surface's painted reflection's map as its draw reads it (rt_environment.hlsli environment_seen: the coordinate
// from the smooth normal `n`, the eye's, through the draw's matrix rows), the sample as the map holds it (display
// values and alpha), for the item at `at`. False where the item names no painted reflection.
// The share of a glass shell's painted sheen's luminance its traced mirror must hold to give the mirror its colour (below
// it the sheen's colour comes in, whole where the mirror holds nothing): rt_clear.hlsl on screen, rt_shade.hlsli
// rt_look_shells in a mirror.
static const float kSheenHue = 0.25f;
// A glass shell's mirror as the game shows it: its traced mirror where that holds the painted sheen's brightness, else
// raised to it, its own colour kept from kSheenHue of the sheen's luminance up, the sheen's below (open space, a night sky).
float3 rt_sheen_held(float3 traced_mirror, float3 sheen) {
    const float traced_l = dot(traced_mirror, float3(0.2126f, 0.7152f, 0.0722f)), sheen_l = dot(sheen, float3(0.2126f, 0.7152f, 0.0722f));
    return traced_l >= sheen_l ? traced_mirror
                               : lerp(sheen, traced_mirror * (sheen_l / max(traced_l, 1e-6f)), saturate(traced_l / max(kSheenHue * sheen_l, 1e-6f)));
}
bool rt_environment_sample(uint at, float3 n, float roughness, out float4 sample_) {
    sample_ = float4(0.0f, 0.0f, 0.0f, 0.0f);
    const uint block = g_items.Load(at + 84u);
    if (block == 0u) {
        return false;
    }
    const uint4 head = g_items.Load4(block);
    if ((head.w & kCoordEnvironment) == 0u) {
        return false;
    }
    const float4 c0 = asfloat(g_items.Load4(block + 16u)), c1 = asfloat(g_items.Load4(block + 32u)), c2 = asfloat(g_items.Load4(block + 48u));
    // The draw's matrix (word 7): its place rows, or for a draw whose vertices name their own (word 10) the first
    // matrix's normal rows, as program.hlsli eye_normal_skinned reads them. Its scale is the cube root of its volume.
    const uint row = mesh_at(8u) + g_items.Load(at + 28u) * 16u + (g_items.Load(at + 40u) != 0u ? 48u : 0u);
    const float3x3 m = float3x3(asfloat(g_rows.Load3(row)), asfloat(g_rows.Load3(row + 16u)), asfloat(g_rows.Load3(row + 32u)));
    const float scale = pow(max(abs(determinant(m)), 1e-12f), 1.0f / 3.0f);
    const uint space = head.y & 3u;
    float3 e = n * scale;  // ENV_EYE
    if (space == 1u) {
        e = normalize(mul(n, m));  // the model's own: the place rows turned back (transpose), unit as its vertices hold it
    } else if (space == 2u) {
        e = rt_world_dir(n) * scale;
    }
    const float4 c = float4(e, 1.0f);
    const float q = (head.y & 4u) != 0u ? dot(c, c2) : 1.0f;
    if (!(abs(q) > 1e-6f)) {
        return false;
    }
    float2 uv = float2(dot(c, c0), dot(c, c1)) / q;
    const uint map = head.x;
    uint map_width, map_height;
    g_textures[NonUniformResourceIndex(map)].GetDimensions(map_width, map_height);
    // Addressed as the draw samples its map (block word 2: s | t << 2; 0 clamp, 1 repeat, 2 mirror), the passes' own
    // sampler repeating: a large model's coordinate runs far past the map, and a clamped map reads its edge there where
    // a repeated one reads its streaks again (Space Junk's chrome sides: dark with light streaks, the raster's silver).
    [unroll] for (uint axis = 0u; axis < 2u; ++axis) {
        const uint mode = head.z >> (axis * 2u) & 3u;
        const float size = float(max(axis == 0u ? map_width : map_height, 1u));
        if (mode == 0u) {
            uv[axis] = clamp(uv[axis], 0.5f / size, 1.0f - 0.5f / size);
        } else if (mode == 2u) {
            const float folded = uv[axis] - 2.0f * floor(uv[axis] * 0.5f);  // 0 to 2
            uv[axis] = folded > 1.0f ? 2.0f - folded : folded;
        }
    }
    const float level = roughness * log2(float(max(max(map_width, map_height), 1u)));
    sample_ = g_textures[NonUniformResourceIndex(map)].SampleLevel(g_wrap, uv, level);
    return rt_is_finite(sample_);
}
// Whether the item at `at` reads its map `map` through the normal's coordinate: its painted reflection's map (item word
// 21's block, kCoordEnvironment) is that map. No mesh coordinate reads it, so its sample through the mesh's first
// coordinate is a pattern the game never draws (Koopa Vs1's iron walls black with green rims, its tower in yellow and
// blue spots, for the raster's even teal: ras + lerp(C0, C1, env)). The cook reads such a map black under the program
// (hit_record.rs environment_maps: the traced reflection, and the map along the ray where it meets nothing, are its
// light), and the record's colour is its colour without it: the surface pass and the hit read it the same.
bool rt_map_painted(uint at, uint map) {
    const uint block = g_items.Load(at + 84u);
    return map != 0xFFFFFFFFu && block != 0u && g_items.Load(block) == map && (g_items.Load(block + 12u) & kCoordEnvironment) != 0u;
}
// A metal's painted reflection under its program: the map's mean, not black. A metal's colour is its mirror's tint, and
// the game paints that tint into the map its program adds (the treasure chest's gold: C0 + lerp(C1, map, ras) on GoldIn's
// red and a gold sphere map); read black, the chest's bands were red and yellow-green and every reflection took that
// tint. Any other class keeps it black (its traced reflection is that light; the map's mean as well counted it twice).
// `texture` the map (item word 21's block), `mean` its mean: its smallest level where it has levels, else nine reads of
// its middle level.
// The env_texture rt_program_colour_over takes for the item at `at`: `texture` (rt_metal_painted_mean's), or where the
// item's painted reflection is added over its colour (kLookEnvAdded) its map with kRtEnvAddedOut.
// What a painted reflection's map stands for over a surface's mirror albedo `mirror` (its light along the ray, which
// rt_reflect_out.hlsl multiplies back by that albedo): its share of the look, or a metal's whole; where its stage adds
// over the colour (kLookEnvAdded) a coat the surface's own Fresnel weighs (the albedo itself: 1 here), its colour
// kept whole under it.
float3 rt_painted_light(uint at, float share, float metal, float3 mirror) {
    // A painted surface that shows itself (kLookShowsItself) under a clear coat: the game's picture of it already holds
    // its painted reflection, so the coat mirrors the scene alone. With the map again at its share the castle's purple
    // coins showed their art twice, 1.6 times the game's (RTAAA-009).
    if ((g_items.Load(at + 60u) & kLookShowsItself) != 0u) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    if ((g_items.Load(at + 60u) & kLookEnvAdded) != 0u && metal < 0.5f) {
        return float3(1.0f, 1.0f, 1.0f);
    }
    return max(share, metal) / max(mirror, float3(0.05f, 0.05f, 0.05f));
}

// A map's mean: its smallest level where it has levels, else nine reads of its middle level (0 where not finite).
float4 rt_map_mean(uint map) {
    uint width, height, levels;
    g_textures[NonUniformResourceIndex(map)].GetDimensions(0u, width, height, levels);
    float4 mean = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (levels > 1u) {
        mean = g_textures[NonUniformResourceIndex(map)].SampleLevel(g_wrap, float2(0.5f, 0.5f), float(levels - 1u));
    } else {
        [unroll] for (uint k = 0u; k < 9u; ++k) {
            mean += g_textures[NonUniformResourceIndex(map)].SampleLevel(g_wrap, float2(float(k % 3u) + 0.5f, float(k / 3u) + 0.5f) / 3.0f, 0.0f);
        }
        mean /= 9.0f;
    }
    return rt_is_finite(mean) ? mean : float4(0.0f, 0.0f, 0.0f, 0.0f);
}

// env_sample for rt_program_colour_over: an added painted reflection's map where the game reads it (through the
// coordinate the smooth normal `n` makes, rt_environment_sample), its mean where that read fails, else `mean` (a
// metal's). At the mean the sprite the Flip-Swap panels add over their blue, their white dashes on the bevels, was
// spread to a faint even grey (RTAAA-015).
float4 rt_env_added_mean(uint at, float3 n, uint env, float4 mean) {
    if ((env & kRtEnvAddedOut) == 0u) {
        return mean;
    }
    float4 seen;
    return rt_environment_sample(at, n, 0.0f, seen) ? seen : rt_map_mean(env & kRtMapIndex);
}

uint rt_env_added_out(uint at, uint texture) {
    const uint block = g_items.Load(at + 84u);
    if ((g_items.Load(at + 60u) & kLookEnvAdded) == 0u || block == 0u || (g_items.Load(block + 12u) & kCoordEnvironment) == 0u ||
        g_items.Load(block) == 0xFFFFFFFFu) {
        return texture;
    }
    return (g_items.Load(block) & kRtMapIndex) | kRtEnvAddedOut;
}

bool rt_metal_painted_mean(uint at, out uint texture, out float4 mean) {
    texture = 0xFFFFFFFFu;
    mean = float4(0.0f, 0.0f, 0.0f, 0.0f);
    const uint block = g_items.Load(at + 84u);
    if ((g_items.Load(at + 44u) & 255u) != kClassMetal || block == 0u || (g_items.Load(block + 12u) & kCoordEnvironment) == 0u) {
        return false;
    }
    const uint map = g_items.Load(block);
    if (map == 0xFFFFFFFFu) {
        return false;
    }
    uint width, height, levels;
    g_textures[NonUniformResourceIndex(map)].GetDimensions(0u, width, height, levels);
    if (levels > 1u) {
        mean = g_textures[NonUniformResourceIndex(map)].SampleLevel(g_wrap, float2(0.5f, 0.5f), float(levels - 1u));
    } else {
        [unroll] for (uint k = 0u; k < 9u; ++k) {
            mean += g_textures[NonUniformResourceIndex(map)].SampleLevel(g_wrap, float2(float(k % 3u) + 0.5f, float(k / 3u) + 0.5f) / 3.0f, 0.0f);
        }
        mean /= 9.0f;
    }
    if (!rt_is_finite(mean)) {
        mean = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return false;
    }
    texture = map;
    return true;
}
// A clear thing's art under full light (item word 12) in linear light, held under 0.9 a channel as the hit shading holds
// an albedo.
// Item word 20 of glass the game draws over a copy of the frame (rt_glue.cpp kRtFramedCopy; its word 8 no map).
static const uint kRtFramedCopy = 0xFFFFFFFEu;
// The same over a mirror's view (rt_glue.cpp kRtFramedMirror): its share mixes the traced mirror's light.
static const uint kRtFramedMirror = 0xFFFFFFFDu;
// The clear layer's framed alpha (rt_surface.hlsl g_framed, rt_clear.hlsl): over 0.75 glass over the frame's copy, 0.25
// to 0.75 over a mirror's view, kRtShellLeast to kRtShellMost a glass shell whose colour is its painted reflection, its
// program's alpha from the least to the most (0 none).
static const float kRtShellLeast = 4.0f / 255.0f, kRtShellMost = 60.0f / 255.0f;
// The clear layer's colour alpha (rt_surface.hlsl g_base for the second layer; rt_clear.hlsl, rt_transmit.hlsl): 0 the
// record's colour alone, kRtLayerOwn the mesh's own (its maps and vertex colour) with no alpha the game blends it by,
// from kRtLayerPaint to 1 the game's own colour (its program's, a code-drawn sea's) with that alpha from 0 to 1.
static const float kRtLayerOwn = 0.25f, kRtLayerPaint = 0.5f;
// A code-drawn sea's own paint (rt_glue.cpp rt_sea_block): item word 23's flag, word 17 its block (a byte in g_items).
static const uint kRtOpticsSea = 1u << 31u;
// Item word 23 (rt_glue.cpp kRtOpticsDrawnOpaque): a clear layer's draw the game draws opaque, its alpha covering nothing.
static const uint kRtOpticsDrawnOpaque = 1u << 30u;
// Item word 23 of a solid (rt_glue.cpp kRtOpticsPastCopy): drawn after the copy of the frame a code-drawn sea shows
// through itself (an ocean ring's pipe), so not seen through that sea (rt_transmit.hlsl transmit_look).
static const uint kRtOpticsPastCopy = 1u << 29u;
static const uint kRtSeaPattern = 1u, kRtSeaSphere = 2u, kRtSeaVertexAlpha = 1u, kRtSeaEnvironment = 2u, kRtSeaMask = 4u;
// What of the light that shows through a body of water its draw keeps, by the game's blend at its paint's alpha `a`:
// 1 - a of it, and where a code-drawn sea adds the frame behind it tinted (its block's row 2), that tint's share of a.
float3 rt_paint_keeps(uint at, float a) {
    const bool sea = (g_items.Load(at + 92u) & kRtOpticsSea) != 0u;
    const float3 tint = sea ? saturate(asfloat(g_items.Load3(g_items.Load(at + 68u) + 32u))) : float3(0.0f, 0.0f, 0.0f);
    return (1.0f - a) + a * tint;
}
// What of what lies behind a water sheet its paint covers, as the game draws it (`alpha` its program's at the place,
// `at` the item's first byte): blended, by that alpha; drawn opaque (kRtOpticsDrawnOpaque), whole, or where its program
// alpha-tests (kItemAlphaTested) whole where the alpha passes the material's threshold (item word 9) and nothing where it
// fails. Blended by its alpha, Beach Bowl's lagoon sheets (cxseamat, drawn opaque and faded into the sand by their test)
// laid a teal veil over the shallows where the game shows the sand through clear water.
// The share of what a water sheet's paint covers (rt_paint_cover) that it keeps under ray tracing where a bed lies near
// under it: the traced way (its loss and colour, rt_transmit.hlsl kPaintedWay) and the traced mirror carry the rest.
// Over shallows the game's paint stands for the water's depth and its sky together, which the tracer gives; whole, it
// laid a flat turquoise the bed hardly showed through (Beach Bowl's shallows teal over the sand). Over deep water the
// paint is the sea's body as the game shows it: its share rises to whole as the way under it loses its bed (the square
// of rt_water_cover: a lagoon's few metres stay clear; rt_transmit.hlsl). At half over every sea Buoy Base's read half
// the game's brightness, near navy, and Beach Bowl's lagoon still a flat teal over its sand; at 0.2 its shallows a
// milky mint where the owner asks for clear water (12-08).
static const float kWaterPaintShare = 0.08f;
float rt_water_paint_share(float way, float bottomless) {
    const float deep = rt_water_cover(way);
    return lerp(kWaterPaintShare, 1.0f, max(saturate(bottomless), deep * deep));
}
float rt_paint_cover(uint at, float alpha) {
    if ((g_items.Load(at + 92u) & kRtOpticsDrawnOpaque) == 0u) {
        return saturate(alpha);
    }
    if ((g_items.Load(at + 4u) & kItemAlphaTested) == 0u) {
        return 1.0f;
    }
    return alpha >= asfloat(g_items.Load(at + 36u)) ? 1.0f : 0.0f;
}
float3 rt_clear_art(uint at) {
    const uint colour = g_items.Load(at + 48u);
    return min(rt_lin(float3(float(colour & 255u), float(colour >> 8u & 255u), float(colour >> 16u & 255u)) / 255.0f), 0.9f);
}
// By a given art colour (linear): the pixel's own, as its program gives it (its maps and vertex colour: rt_transmit.hlsl
// takes the clear layer's), where the record's colour is the material's alone (rt_clear_through).
float3 rt_clear_through_art(uint at, float3 art_given) {
    const float3 art = max(art_given, 0.002f);
    const float ior = rt_clear_ior(at);
    const uint keep = g_items.Load(at + 60u) & 255u;
    const bool ice = ior >= 1.295f && ior <= 1.325f;
    const float k = keep != 0u ? float(keep) / 255.0f : ior >= 1.7f ? 0.12f : ice ? 0.15f : 0.1f;
    float3 through = lerp(float3(1.0f, 1.0f, 1.0f), art, k);
    if (keep == 0u && !ice && ior < 1.7f) {
        // Clear glass keeps at least 0.85 of white's luminance: what it takes, scaled down to that.
        const float lum = dot(through, float3(0.2126f, 0.7152f, 0.0722f));
        through = lum < 0.85f ? 1.0f - (1.0f - through) * (0.15f / max(1.0f - lum, 1e-4f)) : through;
    }
    return through;
}
float3 rt_clear_through(uint at) {
    const uint colour = g_items.Load(at + 48u);
    return rt_clear_through_art(at, rt_lin(float3(float(colour & 255u), float(colour >> 8u & 255u), float(colour >> 16u & 255u)) / 255.0f));
}
// What one face of a clear thing passes: half its body (the square root of its through-colour) and half of what a
// clear sheet of its index passes, the light reflected between its two faces counted (Stokes: a sheet passes
// (1 - R) / (1 + R), R = ((n - 1) / (n + 1))^2 head on): glass 0.961 a face, crystal 1.78 0.924, a bubble 1.33 0.990.
// By 1 - R a face, a sheet's inner reflections lost, a crystal cage passed 0.85 of the sun before its tint and the
// star ball inside it read dim (L-CRY-sdcage); a clear crystal sheet now passes 0.854, glass 0.923.
float rt_sheet_face(float n) {
    const float r = (n - 1.0f) / (n + 1.0f);
    const float reflected = r * r;
    return sqrt((1.0f - reflected) / (1.0f + reflected));
}
float3 rt_clear_face(uint at) {
    return sqrt(rt_clear_through(at)) * rt_sheet_face(rt_clear_ior(at));
}

// What the blended things on a ray let through, rgb; `first`: how far along the first of them stands (-1:
// none). Every candidate is weighed and none committed (the product does not care for order), at most four: glass and
// crystal their colour's square root (the absorption exp(-sigma t) with kGlassTint 0.5: the thickness cancels) by
// 1 - F at normal incidence (by its index: rt_clear_face); water 0.9 once a ray (a body of water is drawn as several sheets at one
// place: the surface, its back face, a cup; the others weigh nothing and do not count to the four); a translucent
// thing (a cloud, a ghost, jelly, steam, a fall) none under 0.4 alpha at the hit and half from 0.6;
// what glows, what is painted and the rest nothing. A draw that only
// adds light to the frame (item word 1 kItemAdds: a drawn light cone, a beam) takes nothing from the ray.
// The sun's light on a bed under water, focused and spread by the waves overhead (analytic refractive caustics): the
// sun's ray from the bed crosses the surface `depth` units up at item `item`'s triangle `triangle_`; the map from
// the surface to the bed along the refracted ray moves a point by depth (1 - 1/1.333) times the surface's slope, so
// its Jacobian is I + c H (H the waves' curvature there, rt_waves.hlsli sea_curvature, in the water mesh's space) and
// the light on the bed is 1 / |det(I + c H)|: bright lines where the waves focus it, darker between, its mean 1.
// It fades in over the first 40 units (no lines on a wet shore) and out with the water's clear way (deep beds take
// the light even). Waves shorter than the sun's disc at that depth focus nothing that shows (the footprint).
static const float kCausticMost = 4.0f;
float caustic_there(uint item, uint triangle_, float2 where_, float depth) {
    const uint at = g_at.x + item * kItemBytes;
    const uint4 first = g_items.Load4(at), second = g_items.Load4(at + 16u);
    if (first.z >= kMeshNone || !(depth > 0.0f)) {
        return 1.0f;
    }
    const float fade = exp(-depth / rt_water_clear()) * smoothstep(0.0f, 40.0f, depth);
    if (!(fade > 1e-3f)) {
        return 1.0f;
    }
    const uint stream = g_items.Load(at + 40u);
    const uint arena = first.z;
    const uint base = mesh_at(arena);
    const uint3 corner = triangle_corners(first, second, triangle_);
    float3 q[3];
    float4 r0 = float4(0.0f, 0.0f, 0.0f, 0.0f), r1 = r0, r2 = r0;
    for (uint c = 0u; c < 3u; ++c) {
        const uint row = vertex_rows(arena, base, second.w, stream, corner[c]);
        r0 = asfloat(g_rows.Load4(row));
        r1 = asfloat(g_rows.Load4(row + 16u));
        r2 = asfloat(g_rows.Load4(row + 32u));
        q[c] = asfloat(arena_words(arena, base + second.z + corner[c] * 12u));
    }
    const float3 at_mesh = q[0] * (1.0f - where_.x - where_.y) + q[1] * where_.x + q[2] * where_.y;
    const float3 n_mesh = cross(q[1] - q[0], q[2] - q[0]);
    if (!(dot(n_mesh, n_mesh) > 1e-18f)) {
        return 1.0f;
    }
    // The surface's point and normal in the eye's space, then the waves' world (rt_wave_world: the surface's field).
    const float4 hm = float4(at_mesh, 1.0f);
    const float3 at_eye = float3(dot(r0, hm), dot(r1, hm), dot(r2, hm));
    const float3 n_eye = float3(dot(r0.xyz, n_mesh), dot(r1.xyz, n_mesh), dot(r2.xyz, n_mesh));
    if (!(dot(n_eye, n_eye) > 1e-18f)) {
        return 1.0f;
    }
    const float deep = depth;
    const float3 h = sea_curvature(rt_wave_world(at_eye), rt_world_dir(normalize(n_eye)), max(2.0f * g_sun.w * deep, 1.0f),
                                   sea_calm(g_items.Load(at + 60u)));
    const float c = deep * (1.0f - 1.0f / 1.333f);
    const float det = (1.0f + c * h.x) * (1.0f + c * h.z) - c * c * h.y * h.y;
    const float focus = min(1.0f / max(abs(det), 1.0f / kCausticMost), kCausticMost);
    return lerp(1.0f, focus, fade);
}

// Aerated water: a waterfall's sheet, foam, spray (NEBULA_HIT class 10; and falling water the old cook made clear glass
// at index 1.33 and roughness 8: rt_clear_fall). Never a metre of sea: a veil kFoamVeil units through where its art
// leaves gaps; in the clear layer its face is its art as the game paints it (rt_clear.hlsl); its pixels are reactive
// for the upscalers. Its class: rt_frame.hlsli kClassWaterFoam. A fall is water: its clear stretches glossy
// (kFallGloss: the Fresnel mirror of the sky, the cliffs and the sun's glint, as the pools above and below it), its
// white water no rougher than kFoamRough (wet droplets still glint), by the art's whiteness between the two
// (rt_surface.hlsl).
static const float kFallGloss = 0.08f, kFoamRough = 0.45f;
// How white a fall's art is at a pixel: its least channel (display values) from kFoamClear (clear water) to
// kFoamWhite (foam). White water is white in every channel; a tinted stretch (Beach Bowl's cyan bands) is not.
static const float kFoamClear = 0.55f, kFoamWhite = 0.9f;
float rt_fall_white(float3 art_shown) {
    return smoothstep(kFoamClear, kFoamWhite, min(art_shown.r, min(art_shown.g, art_shown.b)));
}
// A fall's paint (the owner, 12-08: its water "more clear", "reflective and natural", in the colour of the darker
// sea it falls into): laid at kFallTintCover of the game's cover where the art is not white, whole where it is. Its
// clear stretches take the colour deep water shows on the stage (rt_water_scattered: kWaterBody under the stage's sky
// and the sun by its visibility, every body of water's one colour), the art's grey over kFallArtGrey giving their
// streaks; its white water its art, lit. Behind the rest, the view through the sheet, bent by its face
// (rt_transmit.hlsl), and over all but the white water the Fresnel mirror (rt_clear.hlsl). By the art's own cyan the
// fall stood apart from the sea's turquoise; by its grey tinted toward the water's hue at 0.4 of the cover it read a
// pane over its rock, paler than the lagoon beside it. `cover` the game's, `white` rt_fall_white's; linear `art`, `lit`
// the light its program takes, `sun_v` the sun's visibility at the sheet.
static const float kFallTintCover = 0.5f, kFallArtGrey = 0.55f;
float rt_fall_cover(float cover, float white) {
    return cover * lerp(kFallTintCover, 1.0f, white);
}
float3 rt_fall_paint(float3 art, float white, float3 lit, float3 sun_v) {
    const float streak = clamp(dot(art, float3(0.2126f, 0.7152f, 0.0722f)) / kFallArtGrey, 0.6f, 1.4f);
    return lerp(rt_water_scattered(1e30f, sun_v) * streak, art * lit, white);
}
static const float kFoamVeil = 18.0f;  // units at normal incidence (10 to 25: a fall's clear gaps)
static const float kFoamReactive = 0.85f;

static const uint kItemAdds = 1u << 27u;  // rt_glue.cpp kRtItemAdds: blend add, destination factor one, not a clear class
// `on_water`: the ray leaves from a water surface (the second layer's water): the point is on the water, never under
// it, so a layer the ray meets (the next crest of its own waves, the sheet it is drawn twice as) is a face crossed
// and no way under water.
float3 let_through_from(float3 origin, float3 direction, float reach, bool on_water, out float first) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0f;
    ray.TMax = reach;
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE, kMaskBlended, ray);
    float3 tint = float3(1.0f, 1.0f, 1.0f);
    uint weighed = 0u;
    bool watered = false;
    first = -1.0f;
    // The way the ray runs inside water: its water layers' count (hits within kWaterLayer of a layer met
    // are that layer) and the nearest and farthest.
    uint waters = 0u;
    float water_near = 3.0e38f, water_far = 0.0f;
    while (query.Proceed()) {
        const uint item = rt_hit_item(query.CandidateInstanceID());
        const uint at = g_at.x + item * kItemBytes;
        if ((g_items.Load(at + 4u) & kItemAdds) != 0u) {
            continue;
        }
        const uint class_ = g_items.Load(at + 44u) & 255u;
        float3 passes = float3(1.0f, 1.0f, 1.0f);
        bool counts = true;
        if (class_ == kClassGlass) {
            // The body's transmittance (its class's through-colour), half a body a face, and 1 - F a face
            // by its index.
            passes = rt_clear_face(at);
        } else if (class_ == kClassWater) {
            const float t_water = query.CandidateTriangleRayT();
            if (waters == 0u || (abs(t_water - water_near) > kWaterLayer && abs(t_water - water_far) > kWaterLayer)) {
                ++waters;
                water_near = min(water_near, t_water);
                water_far = max(water_far, t_water);
            }
            counts = !watered;
            passes = !counts ? float3(1.0f, 1.0f, 1.0f)
                             : 0.98f * (rt_part(kPartTransmit) >= 2u  // 1 - F head on; the caustics with the clear layer
                                           ? caustic_there(item, query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics(),
                                                           on_water ? 0.0f : query.CandidateTriangleRayT())
                                           : 1.0f).xxx;
            watered = true;
        } else if (class_ == kClassWaterFoam) {
            // A fall's veil: its water and the half its droplets scatter away.
            passes = 0.5f * rt_water_absorb(kFoamVeil);
        } else if (class_ == kClassTranslucent) {
            passes = (1.0f - 0.5f * smoothstep(0.4f, 0.6f, alpha_there(item, query.CandidatePrimitiveIndex(),
                                                                       query.CandidateTriangleBarycentrics()))).xxx;
        } else {
            continue;
        }
        tint *= passes;
        const float t = query.CandidateTriangleRayT();
        first = first < 0.0f ? t : min(first, t);
        if (counts && ++weighed == 4u) {
            query.Abort();
        }
    }
    // One layer: the point is under that water, the way is to it; two or more: the ray crosses a body of water.
    if (waters != 0u && !on_water) {
        const float way = waters == 1u ? water_near : water_far - water_near;
        tint *= rt_water_absorb(way);
    }
    return tint;
}
float3 let_through(float3 origin, float3 direction, float reach, out float first) {
    return let_through_from(origin, direction, reach, false, first);
}

// Whether anything of `mask` stands on the ray (occluder_at).
bool blocked(float3 origin, float3 direction, float reach, uint mask, bool any, out uint met) {
    return occluder_at(origin, direction, reach, mask, any, met) >= 0.0f;
}

// Whether anything of `mask` but the items of slot `own` stands on the ray before `reach`. With `body` (a light's
// shadow), of that slot the items that glow this frame (item word 14 bit 25) are passed over, and its other items only
// inside the light's own sphere (`sphere`: its centre and radius, the emitter's place): a light is one a model, made of
// its glowing parts (rt_walk.cpp rt_emitter), whose sphere is the source itself (a skinned glowing body's light at the
// middle of its joints, a glowing shell about a plain core); beyond it the model's other parts (the rock about a lava
// sea) shadow it. Without `body`, every item of the slot (a clump's sun ray). The walk ends at the first such hit:
// every candidate is offered (forced non-opaque); a cutout's only where its texture is there (a
// railing's holes let the lamp through).
// `plain`: blocked's walk instead, the same answer as blocked(origin, direction, reach, mask, true, met) (`own`, `body`
// and `sphere` unread): forced opaque unless the mask holds cutouts, the first hit ends it, a cutout's only where its
// texture is there. One walk for both, so a caller that picks between them by its `own` traces one ray query, not two.
bool shadow_walk(float3 origin, float3 direction, float reach, uint mask, uint own, bool body, float4 sphere, bool plain) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0f;
    ray.TMax = reach;
    const uint flags = plain ? ((mask & kMaskCutout) != 0u ? RAY_FLAG_NONE : RAY_FLAG_FORCE_OPAQUE) |
                                   RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH
                             : RAY_FLAG_FORCE_NON_OPAQUE;
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(g_scene, flags, mask, ray);
    while (query.Proceed()) {
        if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) {
            continue;
        }
        const uint id = query.CandidateInstanceID();
        if ((rt_hit_kind(id) & kKindDropKept) == kKindDropKept && rt_sun_ray(mask)) {
            continue;  // a caster whose shadow the game draws (nearest_on_ray)
        }
        bool passed = false;
        const uint at = g_at.x + rt_hit_item(id) * kItemBytes;
        if (!plain && g_items.Load(at) == own) {
            passed = !body || (g_items.Load(at + 56u) >> 25u & 1u) != 0u;
            if (!passed) {  // a plain part of the light's model: inside the light's sphere it is the source
                const float3 from_light = ray.Origin + ray.Direction * query.CandidateTriangleRayT() - sphere.xyz;
                passed = dot(from_light, from_light) < sphere.w * sphere.w;
            }
        }
        if (!passed && ((rt_hit_kind(id) & kKindCutout) == 0u ||
                        cutout_there(rt_hit_item(id), query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics(),
                                     ray.Origin + ray.Direction * query.CandidateTriangleRayT()))) {
            query.CommitNonOpaqueTriangleHit();
            query.Abort();
        }
    }
    rt_count(17u);
    return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}
bool blocked_but(float3 origin, float3 direction, float reach, uint mask, uint own, bool body, float4 sphere) {
    return shadow_walk(origin, direction, reach, mask, own, body, sphere, false);
}

// What an emitter adds at a surface unshadowed, as a share of the surface's own colour: its intensity over the
// distance squared and its own size squared, by the surface's facing max(n.l, 0) (no wrap),
// ending at its reach without a step. Nothing on the thing it belongs to (`self`: the receiver's slot where it
// is a light's body, 0xFFFFFFFF none: a light of no body, slot NEBULA_NONE32, is no receiver's own) nor past its reach.
// `place`: the light's centre and radius, for its own-body sphere (shadow_walk), its shadow ray's spread
// (rt_toward_light) and a highlight's widening, a disc's too.
// A lamp's beam (rt_emitters.h kRtEmitterBeam): lit from the disc's point over the surface, along its way only, as
// wide as the disc and the spread (its kind word's bits 16-31, 1/4096 each) a unit along it, with an edge that softens
// with the distance (an extended source's penumbra: kBeamEdge of its width there, kBeamSpread of the way past the
// disc), fading to its reach as (1 - (d / reach)^2)^2; its colour the share it adds at the disc, at any distance in a
// beam with no spread (a searchlight's light runs on parallel), over the cone's width squared in one with a spread (a
// headlamp's spreads as it goes).
static const uint kRtEmitterBeam = 3u;
static const float kBeamEdge = 0.15f, kBeamSpread = 0.06f;
float3 emitter_light(uint emitter, float3 at, float3 facing, uint self, out float4 place, out uint slot) {
    place = asfloat(g_drops.Load4(emitter));
    const float4 colour = asfloat(g_drops.Load4(emitter + 16u));
    slot = g_drops.Load(emitter + 32u);
    const uint kind_word = g_drops.Load(emitter + 36u);
    const bool beam = (kind_word & 0xFFFFu) == kRtEmitterBeam;
    const float beam_spread = beam ? float(kind_word >> 16u) * (1.0f / 4096.0f) : 0.0f;
    float beam_share = 1.0f;
    // A disc (a glowing mesh's kind 1, its word 40 bits 0-2 = 5): lit from its point nearest the surface (Karis 2013,
    // area lights' representative point), by its own cosine there, one-sided unless bit 3. The centre stays `place`:
    // a sphere or a spread about the nearest point would leave up to half the disc out and take its far side as a
    // blocker.
    float3 lit_from = place.xyz;
    float disc_cosine = 1.0f;
    const uint shape = g_drops.Load(emitter + 40u);
    if ((g_drops.Load(emitter + 36u) == 1u && (shape & 7u) == 5u) || beam) {
        float3 n = float3(float2(shape >> 4u & 0x3FFFu, shape >> 18u) * (2.0f / 16383.0f) - 1.0f, 0.0f);
        n.z = 1.0f - abs(n.x) - abs(n.y);
        const float fold = saturate(-n.z);
        n.xy += float2(n.x >= 0.0f ? -fold : fold, n.y >= 0.0f ? -fold : fold);
        n = normalize(n);
        const float3 off = at - place.xyz;
        float3 across = off - dot(off, n) * n;
        const float wide = length(across);
        across *= wide > place.w ? place.w / wide : 1.0f;
        lit_from += across;
        const float3 back = at - lit_from;
        const float c = dot(back, n) * rsqrt(max(dot(back, back), 1e-4f));
        disc_cosine = beam ? 1.0f : (shape & 8u) != 0u ? abs(c) : max(c, 0.0f);
        if (beam) {
            const float along = dot(off, n);
            const float width = place.w + beam_spread * max(along, 0.0f);
            const float soft = kBeamEdge * width + kBeamSpread * max(along, 0.0f);
            const float end = along / max(colour.w, 1.0f);
            const float fade = saturate(1.0f - end * end);
            const float spread_over = place.w / max(width, 1e-3f);
            beam_share = along > 0.0f ? (1.0f - smoothstep(width - soft, width + soft, wide)) * fade * fade * spread_over * spread_over : 0.0f;
        }
    }
    const float3 to = lit_from - at;
    const float far2 = dot(to, to);
    // Within its reach only (a reach of 0 lights nothing, so the window's division never sees 0).
    if ((self != 0xFFFFFFFFu && slot == self) || !(far2 < colour.w * colour.w)) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float facing_it = max(dot(facing, to) * rsqrt(max(far2, 1e-4f)), 0.0f);
    if (beam) {
        return colour.rgb * (facing_it * beam_share);
    }
    const float fade = 1.0f - far2 / (colour.w * colour.w);
    // r^2 / (d^2 + r^2): finite where a light of no size stands on the point itself (0 there, as everywhere for it).
    const float near_ = place.w * place.w;
    return colour.rgb * (near_ > 0.0f ? near_ / (far2 + near_) : 0.0f) * (facing_it * fade * fade * disc_cosine);
}

// ---- The surface images (rt_surface.hlsl writes them; every later pass reads them) ----
// S.guide   r eye distance, g and b the object's slot in two parts (each whole in a half float), a the smooth normal
//           packed (rt_pack_normal; 0: no surface: every later pass leaves the pixel)
// S.normal  rg the smooth normal, ba the geometric normal, each on the octahedral map (rt_oct)
// S.motion  xy the point's move in pixels to where it was, z its eye distance there (0: unknown), w the lift: how far
//           along the geometric normal the smooth surface's point lies (a ray leaves from at + n * (skin + lift))
// S.material r roughness, g metal, b class (low 4 bits) and flags (high 4: 16 lit, 32 emissive, 64 a painted
//           reflection, 128 drawn from both sides), a the share of its look a painted reflection carries
// S.base    rgb the surface's colour under full light (the record's colour by its first map), a its alpha

static const uint kSurfaceLit = 16u, kSurfaceEmissive = 32u, kSurfaceEnvironment = 64u, kSurfaceTwoSided = 128u;
// The hit record's flags (nebula_model.h NEBULA_HIT_*) a pass reads from item word 11: its colour is the record's
// alone (rt_measure.rs HIT_BASE_ALONE: a painted reflection's tint over the dark base its first map is), so its map
// gives its alpha, never its colour.
static const uint kHitBaseAlone = 64u;

// A pixel's surface as the surface pass left it.
struct RtSurface {
    float away;        // eye distance
    float3 at;         // the eye-space place
    float3 smooth_;    // the shading normal, toward the eye
    float3 normal;     // the geometric normal, toward the eye
    float lift;        // the smooth surface's point over the geometric (S.motion.w)
    uint slot;         // the object's slot
    float skin;        // how far off the surface a ray leaves (the depth's steps grow with distance)
    float3 origin;     // where a ray toward a light leaves from on the lit side
};

// The opaque layer's place comes from the depth at full precision; the blended layer's (which has no depth of its own)
// from the guide's distance.
RtSurface rt_surface(int2 pixel, float4 guide, float4 normals, float lift) {
    RtSurface s;
    const float2 centre = float2(pixel) + 0.5f;
    s.away = rt_second_layer() ? guide.r : -rt_eye_z(g_depth, g_depth_map.Load(int3(pixel, 0)));
    s.at = rt_eye_ray(g_ray, centre) * s.away;
    s.smooth_ = rt_unoct(normals.rg);
    s.normal = rt_unoct(normals.ba);
    s.lift = lift;
    s.slot = uint(guide.g) + uint(guide.b) * 1024u;
    s.skin = max(0.003f * s.away, 0.5f);
    s.origin = s.at + s.normal * (s.lift + s.skin);
    return s;
}

#endif
