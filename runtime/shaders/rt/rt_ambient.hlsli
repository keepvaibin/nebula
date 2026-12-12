// SPDX-License-Identifier: GPL-3.0-only
// A draw's own light against the frame's and the floors of the sky and bounce light a surface the eye sees takes: one
// rule for the composite (rt_apply.hlsl), the hits the eye sees (rt_shade.hlsli), the reflections' rough lobe
// (rt_reflect_out.hlsl) and the radiance cache (rt_sharc.hlsl). Needs g_items (the item table, t1) and rt_frame.hlsli
// before it.
#ifndef NEBULA_RT_AMBIENT_HLSLI
#define NEBULA_RT_AMBIENT_HLSLI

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
// The frame's ambient hue at a luminance of 1 (g_sun_curve[0], the display's, by sRGB's decode as every raster colour);
// the sky's where it is not known; none where neither has any. Each floor's strength is a luminance of its own (the
// art's fill, a share of the sun): by the hue at the sky's strength over the sky's luminance, the sky's cancelled, and a
// sky of none left no floor at all (C8).
float3 rt_ambient_hue(float3 sky) {
    const float3 luma = float3(0.2126f, 0.7152f, 0.0722f);
    const float3 a = rt_lin(saturate(g_sun_curve[0].rgb));
    if (g_sun_curve[0].w != 0.0f && dot(a, luma) > 1e-5f) {
        return a / dot(a, luma);
    }
    const float s = dot(max(sky, 0.0f), luma);
    return s > 1e-6f ? max(sky, 0.0f) / s : float3(0.0f, 0.0f, 0.0f);
}
float3 rt_frame_ambient(float3 sky) {
    // its hue, at the sky's strength (the frame's lighting sky is the art's ambient share at the dome's hue)
    return rt_ambient_hue(sky) * dot(max(sky, 0.0f), float3(0.2126f, 0.7152f, 0.0722f));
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
    return held * min(own.sky, 1.0f) + rt_ambient_hue(sky) * more * open_;
}
// The least sky and bounce light a surface the eye sees takes (rt_apply.hlsl): the art's fill (g_sun_curve[1].w, the
// frame's ambient share in linear light) by its own ambient's ratio, in the frame's ambient hue; the near field's
// openness takes it where the caller has it. The traced light a face turned from the sun takes is what it sees of the
// sky picture: in space that is the star field, and Ghostly's tower, the Galaxy Reactor's walls and stone and the fire
// rings' cores traced near black (0.02 of light where the art's fill is 0.09) though the game shows them in its ambient
// and the owner's order keeps dark and space stages lit. On a day stage the sky gives more than this (Good Egg's shade
// is its blue sky's), so there it changes nothing.
float3 rt_fill_floor(RtItemLight own, float3 sky) {
    if (!(g_sun_curve[1].w > 0.0f)) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    return rt_ambient_hue(sky) * (own.sky * g_sun_curve[1].w);
}

// The share of the near field's occlusion the floors take: the game's ambient reaches every face alike, and by the
// whole openness Bowser's Star Reactor's arena walls (a trench that sees a quarter of the sky) took 0.025 of light, near
// black, where the game shows them green; at half the contact shade in corners and under things still reads (game
// engines' ambient occlusion at a share).
static const float kFillOcclusion = 0.5f;
// The least share of a face square to the sun's light a face the sun does not reach takes, from the sky and the bounce
// together: a readability floor for a space stage's dark side, which no sky lights. The traced sky, bounce and dome
// fill the rest of the shade as they fall, with their colour; at a third of the sun (the Wii-era floor) every shadow
// read a flat grey wash. A face turned to the sun that something else shades (a cast shadow on sunlit grass or stone)
// takes a twentieth (kShadeOfSunCast), so a cast shadow under a bright sun reads crisp and deep; between them by how
// square it is to the sun (kShadeCastSquare).
static const float kShadeOfSun = 0.14f;
static const float kShadeOfSunCast = 0.05f, kShadeCastSquare = 0.25f;

// The sky and bounce light a surface the eye sees takes, with its floors: `seen` the sky and bounce as the draw takes
// it (rt_item_sky's), at least the art's fill (rt_fill_floor) and, where the sun is traced, its shade's share of the
// sun (kShadeOfSun) in the frame's ambient hue, both by `open_` (the near field's openness) at kFillOcclusion;
// `turned` n.l. One rule for every surface the eye sees, met first (rt_apply.hlsl) or through glass, water or a mirror
// (rt_shade.hlsli rt_hit_radiance_with, the reflections' rough lobe): without it the same wall seen through a pane read
// black where seen bare it reads in the art's fill (C8: Good Egg's tower, the Ghostly pod, the Lava Reactor's cage,
// Snow Cap's core). A floor is the eye's, not light: a lighting ray's hit (the gather, the radiance cache, the
// reference's lighting paths) takes none, as it takes no painted reflection (rt_hit_mirrored).
float3 rt_ambient_floor(RtItemLight own, float3 seen, float3 sky, float open_, float turned, bool sun_traced) {
    const float reach = lerp(1.0f, open_, kFillOcclusion);
    seen = max(seen, rt_fill_floor(own, sky) * reach);
    if (sun_traced) {
        const float square = dot(rt_own_sun(own, rt_sun_facing(1.0f) * own.sun), float3(0.2126f, 0.7152f, 0.0722f));
        const float shade_of_sun = lerp(kShadeOfSun, kShadeOfSunCast, saturate(turned / kShadeCastSquare));
        seen = max(seen, rt_ambient_hue(sky) * (min(own.sky, 1.0f) * shade_of_sun * square) * reach);
    }
    return seen;
}

#endif
