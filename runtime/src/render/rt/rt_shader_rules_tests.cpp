// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The tracer's shader rules that no GPU run is needed to hold, read from the shader sources themselves (the tree's root is
// the argument) and checked by C++ twins of the code that uses them:
//   the world cache's jitter (rt_sharc.hlsli kSharcJitter, used by rt_sharc_key): a point beside a cell's edge
//     reaches both cells over the frames, so the cache's grid does not print as blocks; its normal bins and its
//     coarser-level fallback (never the sky's mean);
//   metal in metal (rt_reflect.hlsl): a mirror ray that meets a smooth metal traces one more mirror ray from it, up to a
//     roughness above zero;
//   the colour Ray Reconstruction takes is linear HDR, the raster's sky with the traced light (rt_light_boundary.hlsl), and
//     its albedo guides are half floats (rt_rr_guides.hlsl);
//   the facing a surface keeps to be the pixel's own (rt_same_surface.hlsli kRtSameFacing) is the host's
//     (rt_denoiser.h);
//   the console's mirror copy is no part of the traced scene (rt_instances.hlsl kPlacedMirrorView);
//   the game's fog over a traced draw is radial (rt_common.hlsli rt_fog_distance);
//   a painted material whose light is painted into its art, and every draw of the sky's dome, shows itself in the
//   real-time surface pass (rt_surface.hlsl rt_shows_itself: item word 15 kLookShowsItself, item flag kItemSky): the
//   title screen's far Earth;
//   the clear layer's refraction tells a pixel's work apart before the loop that traces it (rt_transmit.hlsl
//   transmit_kind): each pixel is written by one of transmit, transmit_under and transmit_glass, the loop runs for the
//   traced alone, and the glass build's class is a constant (its water and falls paths left out of it);
//   a look's leg walks the blended instances once for its shells and its water (rt_shade.hlsli rt_look_shells_met);
//   a cutout's ray asks the cook's states before its alpha map (rt_common.hlsli cutout_there, E2E P1-4);
//   a map is read at its footprint's level, a secondary hit's with several reads (rt_map_bias, kRtHitTaps, E2E P1-7);
//   a hit on a traced ring of water never reads the drawn mesh by the ring's own triangle number, which is past that
//     mesh's end (rt_common.hlsli rt_hit_triangle): on Direct3D 12 that read hung the card;
//   a ray whose start is not a plain number is traced only where its end lies past it (every .hlsl and .hlsli of rt and
//     water): Direct3D 12 and Vulkan both leave a ray that starts past its end undefined.
// Each rule fails when its line in the shader is changed (rt_shader_rules planted faults, the W3 report).
#include "galaxy/render/rt/rt_denoiser.h"

#include <bit>
#include <map>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

namespace {

using namespace galaxy::render;

bool expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
    }
    return condition;
}

std::string g_root = ".";

std::string shader(const char* name) {
    std::ifstream in(g_root + "/runtime/shaders/rt/" + name, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// The number a `static const <type> <name> = <value>` line gives (a float's f, a uint's u and a shift `1u << n` read);
// NaN where the line is missing.
double constant(const std::string& text, const std::string& name) {
    const std::string marker = " " + name + " = ";
    const std::size_t at = text.find(marker);
    if (at == std::string::npos) {
        return std::nan("");
    }
    const std::size_t begin = at + marker.size();
    const std::size_t end = text.find(';', begin);
    std::string value = text.substr(begin, end - begin);
    const std::size_t shift = value.find("<<");
    if (shift != std::string::npos) {
        const double base = std::strtod(value.substr(0, shift).c_str(), nullptr);
        const double by = std::strtod(value.substr(shift + 2u).c_str(), nullptr);
        return base * std::pow(2.0, by);
    }
    return std::strtod(value.c_str(), nullptr);
}

// The text of a function's body: from its signature to the brace that closes it.
std::string body(const std::string& text, const std::string& signature) {
    const std::size_t at = text.find(signature);
    if (at == std::string::npos) {
        return {};
    }
    std::size_t open = text.find('{', at);
    int depth = 0;
    for (std::size_t i = open; i < text.size(); ++i) {
        depth += text[i] == '{' ? 1 : text[i] == '}' ? -1 : 0;
        if (depth == 0) {
            return text.substr(at, i + 1u - at);
        }
    }
    return {};
}

bool holds(const std::string& text, const char* what) { return text.find(what) != std::string::npos; }

// A twin of rt_sharc_key's cell (rt_sharc_tangents, rt_sharc_jittered, the floor by the cell's size) on a surface
// facing +z: the cell a point lands in for one pair of randoms.
std::tuple<int, int, int> jittered_cell(double x, double y, double z, double size, double jitter, double u, double v) {
    // rt_sharc_tangents for n = (0, 0, 1): t = (1, 0, 0), b = (0, 1, 0).
    const double jx = (u * 2.0 - 1.0) * jitter * size;
    const double jy = (v * 2.0 - 1.0) * jitter * size;
    return {static_cast<int>(std::floor((x + jx) / size)), static_cast<int>(std::floor((y + jy) / size)),
            static_cast<int>(std::floor(z / size))};
}

// The world cache's jitter: a point a tenth of a cell from its cell's edge reaches the cell beside it on some frames
// (with the shader's own kSharcJitter), and a point in the cell's middle stays in its own; the key is made of the
// jittered point; the normal bins and the coarser levels as the header says.
bool the_world_cache_is_jittered() {
    const std::string text = shader("rt_sharc.hlsli");
    bool ok = expect(!text.empty(), "rt_sharc.hlsli is read");
    const double jitter = constant(text, "kSharcJitter");
    ok &= expect(jitter > 0.0 && jitter <= 0.5, "kSharcJitter is over 0 and at most half a cell");
    const std::string key = body(text, "uint2 rt_sharc_key(float3 eye_at");
    ok &= expect(holds(key, "rt_sharc_jittered("), "the key is made of the jittered point");
    ok &= expect(holds(body(text, "float3 rt_sharc_jittered("), "kSharcJitter"), "the jitter moves the point by kSharcJitter");
    std::set<std::tuple<int, int, int>> edge, middle;
    std::uint32_t s = 12345u;
    for (int i = 0; i < 256; ++i) {
        s = s * 1664525u + 1013904223u;
        const double u = (s >> 8) / 16777216.0;
        s = s * 1664525u + 1013904223u;
        const double v = (s >> 8) / 16777216.0;
        edge.insert(jittered_cell(0.9 * 8.0, 0.5 * 8.0, 0.5, 8.0, std::isnan(jitter) ? 0.0 : jitter, u, v));
        middle.insert(jittered_cell(0.5 * 8.0, 0.5 * 8.0, 0.5, 8.0, std::isnan(jitter) ? 0.0 : jitter, u * 0.5 + 0.25, v * 0.5 + 0.25));
    }
    ok &= expect(edge.size() >= 2u, "a point by a cell's edge reaches the cell beside it over the frames");
    ok &= expect(middle.size() == 1u, "a point in the cell's middle with small randoms stays in its own cell");
    ok &= expect(constant(text, "kSharcNormalBins") == 16.0, "16 normal bins");
    ok &= expect(constant(text, "kSharcFallbackLevels") >= 1.0, "a lookup tries a coarser level");
    const std::string find = body(text, "bool rt_sharc_find(float3 eye_at");
    ok &= expect(holds(find, "kSharcFallbackLevels") && !holds(find, "rt_sky_mean"), "the fallback is the coarser levels, never the sky's mean");
    return ok;
}

// Metal in metal: the reflections trace one more mirror ray from a smooth metal they meet.
bool metal_reflects_metal() {
    const std::string text = shader("rt_reflect.hlsl");
    bool ok = expect(!text.empty(), "rt_reflect.hlsl is read");
    const double rough = constant(text, "kMetalInMetalRough");
    const double metal = constant(text, "kMetalInMetalMetal");
    ok &= expect(rough > 0.0 && rough <= 0.5, "metal in metal up to a roughness over 0");
    ok &= expect(metal > 0.0 && metal <= 1.0, "metal in metal from a metal share in (0, 1]");
    const std::string test = body(text, "bool rt_metal_in_metal(");
    ok &= expect(holds(test, "kMetalInMetalRough") && holds(test, "kMetalInMetalMetal"), "the test reads both limits");
    const std::string next = body(text, "bool rt_metal_next(");
    ok &= expect(holds(next, "reflect(") && holds(next, "offset_ray_toward(") && holds(next, "rt_closest("),
                 "the bounce is a mirror ray from the metal, started off its face");
    const std::string main_ = body(text, "void main(uint3 id");
    ok &= expect(holds(main_, "rt_metal_in_metal(") && holds(main_, "rt_metal_next("), "the pass asks for the bounce");
    // A block casts fewer rays than its pixels by what it mirrors alone: never where its four are not one material, a raw signal is
    // asked for, or its surface is new; the second ray is a whole block's; and the filter over time holds as many frames as where every pixel
    // casts (cut by the share of rays cast, a dim floor's sheen held a quarter of its frames and shimmered: gold6 D-4). Planted: the cut.
    const std::string rays = body(text, "uint block_rays("), time = body(shader("rt_reflect_time.hlsl"), "void main(uint3 id");
    ok &= expect(holds(rays, "rt_mirror_rays(pbr_luminance(pbr_mirrors(") && holds(rays, "rt_same_surface_before(") && holds(rays, ".r < 1.5f") &&
                     holds(main_, "const bool blocks = (g_more.z & 2048u) == 0u;") && holds(main_, "g_pass.y >= 3u && every &&") &&
                     !holds(time, "left_out") && !holds(time, "frames_now * taps"),
                 "a dim block's fewer rays");
    // A twin: a polished saucer (0.1, metal 1) bounces, brushed steel past the limit and a painted wall do not.
    const auto bounces = [&](double r, double m) { return m >= metal && r < rough; };
    ok &= expect(bounces(0.1, 1.0) && !bounces(0.6, 1.0) && !bounces(0.1, 0.0), "which hits bounce");
    return ok;
}

// The colour Ray Reconstruction takes is linear HDR, all of it: the tracer writes its picture in the encoding the raster's
// sky and effects are drawn in, with its box open (bit 11, rt_walk.h kRtRawSignals), and one pass turns the whole target into
// light right before the denoiser, one shows it right after. A frame whose tracer wrote plain light beside an encoded sky
// gave the denoiser two encodings in one picture and no display curve after it. The albedo guides are half floats.
bool ray_reconstruction_takes_linear_light() {
    const std::string tone = shader("rt_tone.hlsli");
    bool ok = expect(!tone.empty(), "rt_tone.hlsli is read");
    ok &= expect(constant(tone, "kRtToneOpen") == 2048.0, "kRtToneOpen is the raw-signal bit (2048)");
    const std::string curve = body(tone, "float3 rt_tone(float3 c)");
    const std::size_t linear = curve.find("if ((g_more.z & kRtSceneLinear) != 0u) {\n        return light;");
    ok &= expect(linear != std::string::npos && curve.find("return light;", linear + 60u) == std::string::npos,
                 "plain light goes only into a target that holds light");
    ok &= expect(holds(curve, "(g_more.z & kRtToneOpen) != 0u ? pbr_encode_open(light, 1.0f) : pbr_encode_sdr(pbr_display(light, 1.0f))"),
                 "for an outside denoiser the display's encoding, its box open");
    const std::string boundary = body(shader("rt_light_boundary.hlsl"), "void main(uint3 id");
    ok &= expect(holds(boundary, "wide ? rt_wide_to_light(c) : pbr_scene_2020(c, 1.0f)"), "the whole target to light");
    ok &= expect(holds(boundary, "c = min(c, max(traced, 1.0f));") && holds(boundary, "traced = lerp(traced, clear.rgb, saturate(clear.a));") &&
                     holds(boundary, "float3 traced = g_added.Load(int3(id.xy, 0)).rgb;"),
                 "what effects add ends at white, the tracer's own light past it is kept");
    ok &= expect(holds(boundary, "wide ? rt_light_to_wide(light) : pbr_encode_sdr(pbr_display_2020(light, 1.0f))"),
                 "the denoiser's answer shown once");
    const auto source = [](const char* file) {
        std::ifstream in(g_root + file, std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        return text.str();
    };
    for (const char* file : {"/runtime/src/render/streamline_bridge.cpp", "/runtime/src/render/vk/streamline_vk.cpp"}) {
        const std::string rr = body(source(file), "bool evaluate_rr(");
        ok &= expect(holds(rr, "guides.light") && holds(rr, "guides.light_out") && !holds(rr, "in.color") && !holds(rr, "in.output,"),
                     (std::string(file) + ": the denoiser takes and gives light, never the scene's own targets").c_str());
    }
    const std::string guides = shader("rt_rr_guides.hlsl");
    ok &= expect(holds(guides, "RT_FORMAT(rgba16f) RWTexture2D<float4> g_diffuse : register(u0);") &&
                     holds(guides, "RT_FORMAT(rgba16f) RWTexture2D<float4> g_specular : register(u1);"),
                 "the albedo guides are half floats (R6)");
    ok &= expect(!holds(body(guides, "void main(uint3 id"), "rt_tone("), "no guide is tone-mapped");
    // The albedos and the light in one set of primaries, whichever a denoiser asks for; Metal's own program in MetalFX's form.
    ok &= expect(holds(guides, "const bool rec709 = (g_pass.w & 16u) != 0u;") &&
                     holds(guides, "rec709 ? specular : pbr_rec709_to_rec2020(specular)") &&
                     holds(shader("rt_light_boundary.hlsl"), "const bool rec709 = (g_pass.y & 4u) != 0u;"),
                 "the guides and the light change primaries together (GuideForm::rec709)");
    ok &= expect(holds(guides, "#if defined(NEBULA_METAL) && !defined(RT_GUIDES_METALFX)\n#define RT_GUIDES_METALFX 1"),
                 "Metal's guides are MetalFX's: the roughness apart");
    ok &= expect(holds(guides, "RT_FORMAT(r16f) RWTexture2D<float> g_left_alone : register(u4);") &&
                     holds(guides, "g_left_alone[id.xy] = layer && (g_pass.w & 32u) != 0u ? 1.0f : 0.0f;"),
                 "MetalFX's form marks the clear layer its denoiser leaves alone, where it is asked to");
    ok &= expect(holds(guides, "image_at = hit >= kNoOccluder ? kRrFarImage : hit;"), "a sky miss's image is far off, never motionless (R2)");
    ok &= expect(holds(guides, "const float share = image_at > 0.0f ? rr_mirror_share(guide_roughness) : 0.0f;") &&
                     holds(guides, "specular_motion = rr_surface_motion(motion, at, centre);"),
                 "no ray or one of no length: the surface's own motion, never 0 (R3)");
    ok &= expect(holds(guides, "rr_surface_motion(g_motion2.Load(here), at2, centre)") && !holds(guides, "g_specular_motion[id.xy] = float2(0.0f, 0.0f);"),
                 "the clear layer's guides take its own motion, the sky's the camera's");
    return ok;
}

// The facing the shaders keep for the pixel's own surface is the host's.
bool the_facing_limit_is_one_number() {
    const std::string text = shader("rt_same_surface.hlsli");
    bool ok = expect(!text.empty(), "rt_same_surface.hlsli is read");
    ok &= expect(static_cast<float>(constant(text, "kRtSameFacing")) == rt::kRtSameFacing, "kRtSameFacing: 0.96 in both");
    return ok;
}

// The console's mirror copy (the mirror camera's inverted Mario under the ice) is kept in the instance list under mask
// 0, which no ray takes.
bool the_mirror_copy_is_not_traced() {
    const std::string text = shader("rt_instances.hlsl");
    bool ok = expect(!text.empty(), "rt_instances.hlsl is read");
    const double mark = constant(text, "kPlacedMirrorView");
    ok &= expect(mark == 1.0, "kPlacedMirrorView is bit 0 of the placed marks");
    const std::string main_ = body(text, "void main(uint3 id");
    ok &= expect(holds(main_, "if ((tail.w & kPlacedMirrorView) != 0u) {\n        id_mask &= 0x00FFFFFFu;"),
                 "a marked instance's mask is cleared");
    // A twin: an instance of mask 0xFF marked as the copy keeps its id and loses its mask.
    const auto masked = [&](std::uint32_t id_mask, std::uint32_t marks) {
        return (marks & static_cast<std::uint32_t>(std::isnan(mark) ? 0.0 : mark)) != 0u ? id_mask & 0x00FFFFFFu : id_mask;
    };
    ok &= expect(masked(0xFF000123u, 1u) == 0x00000123u && masked(0xFF000123u, 0u) == 0xFF000123u, "the copy is masked out");
    return ok;
}

// The game's fog over a traced draw is radial (rt_common.hlsli rt_fog_distance): a perspective type's distance is the
// eye-space point's length, the same at a 32:9 picture's corner as at its middle; an orthographic type's the depth along
// the view. Every caller hands the point itself, never its depth.
bool the_fog_is_radial() {
    const std::string common = shader("rt_common.hlsli");
    bool ok = expect(!common.empty(), "rt_common.hlsli is read");
    ok &= expect(holds(common, "return (type & 8u) != 0u ? -eye.z : length(eye);"), "perspective fog measures the point's length");
    ok &= expect(holds(body(common, "float4 rt_fog_of(uint at_item, float3 eye)"), "rt_fog_distance(tint >> 24u, eye)"),
                 "rt_fog_of measures by rt_fog_distance");
    const std::string apply = shader("rt_apply.hlsl");
    const std::string clear = shader("rt_clear.hlsl");
    ok &= expect(holds(apply, "rt_fog_of(g_at.x + (hot_item - 1u) * kItemBytes, glow_at)") &&
                     holds(apply, "rt_fogged(g_at.x + (own_item - 1u) * kItemBytes, shown, place_at(pixel.xy))") &&
                     holds(clear, "rt_fogged(at, toned, s.at)"),
                 "every fog call hands the eye-space point");
    for (const std::string* text : {&apply, &clear}) {
        for (const char* call : {"rt_fog_of(", "rt_fogged("}) {
            for (std::size_t at = text->find(call); at != std::string::npos; at = text->find(call, at + 1)) {
                const std::string line = text->substr(at, text->find('\n', at) - at);
                ok &= expect(line.find(".z)") == std::string::npos, "no fog call hands a depth along the view");
            }
        }
    }
    // A twin of rt_fog_distance: a point 4000 units off at a 32:9 picture's corner (90 degrees across, 34 high) and one
    // 4000 ahead fog alike; the depth along the view would put the corner's at 2600, a third less.
    const auto distance = [](std::uint32_t type, double x, double y, double z) {
        return (type & 8u) != 0u ? -z : std::sqrt(x * x + y * y + z * z);
    };
    const double half_w = std::tan(45.0 * 3.14159265358979 / 180.0), half_h = std::tan(17.0 * 3.14159265358979 / 180.0);
    const double corner = 4000.0 / std::sqrt(1.0 + half_w * half_w + half_h * half_h);
    ok &= expect(std::abs(distance(2u, corner * half_w, corner * half_h, -corner) - 4000.0) < 1.0e-6 &&
                     std::abs(distance(2u, 0.0, 0.0, -4000.0) - 4000.0) < 1.0e-6,
                 "the corner's fog is the middle's");
    ok &= expect(distance(10u, corner * half_w, corner * half_h, -corner) == corner, "orthographic fog reads the depth");
    return ok;
}

// A painted material whose light is painted into its art (rt_record.h kRtLookShowsItself, item word 15 bit 28: no
// HIT2_PAINTED_LIT) shows itself in the real-time surface pass (rt_surface.hlsl rt_shows_itself), as the reference's
// (rt_reference.hlsl) does, and so does every draw of the sky's dome (item flag kItemSky, rt_glue.cpp's dome: the
// game's Sky, Air and astro dome draws): rt_apply.hlsl keeps the game's picture of it. The title screen's far Earth
// (EarthFar_v in FileSelectSky's CometNearOrbitSky) is a dome draw whose vertex colours the cook de-bakes; shaded as
// ground it was lit by the traced sun from its first map alone, where the game sums three maps by no light of the
// scene: a grey to black faceted shell under the logo on every GPU (W4E). The rewrite that read the cooked record had
// also dropped the painted bit.
bool a_painted_light_shows_itself() {
    const std::string surface = shader("rt_surface.hlsl");
    const std::string frame = shader("rt_frame.hlsli");
    const std::string reference = shader("rt_reference.hlsl");
    std::ifstream record_in(g_root + "/runtime/src/render/core/rt_record.h", std::ios::binary);
    std::ostringstream record_text;
    record_text << record_in.rdbuf();
    const std::string record = record_text.str();
    bool ok = expect(!surface.empty() && !frame.empty() && !reference.empty() && !record.empty(), "the shaders and rt_record.h are read");
    ok &= expect(constant(frame, "kLookShowsItself") == std::pow(2.0, 28.0) && holds(record, "kRtLookShowsItself = 1u << 28u;"),
                 "the bit is word 15's bit 28 on both sides");
    ok &= expect(constant(frame, "kItemSky") == 16.0 && holds(shader("rt_reflect.hlsl"), "(next.item_flags & kItemSky) != 0u"),
                 "kItemSky is item flag 16, the one the rays read for the dome");
    const std::string shows = body(surface, "bool rt_shows_itself(uint class_, float shines, uint look_index, uint item_flags)");
    ok &= expect(holds(shows, "return shines >= kShowsItself || class_ == kClassEmissive || (look_index & kLookShowsItself) != 0u || "
                              "(item_flags & kItemSky) != 0u;"),
                 "a painted light, the dome, an emissive class or a bright emission shows itself");
    const std::string klass = body(surface, "uint rt_surface_class(uint class_, bool shows_itself, uint shine)");
    ok &= expect(holds(klass, "return class_ == kClassPainted && shine != 0u ? kClassGloss : kClassEmissive;") &&
                     holds(klass, "return class_ == kClassPainted || class_ == kClassEmissive ? kClassGloss : class_;"),
                 "one that shows itself is emissive (a coated painted one gloss under its coat); a de-baked one is lit");
    const std::string pixel = body(surface, "SurfacePixel surface_pixel(int2 pixel, uint item, uint triangle_, float depth, bool second)");
    ok &= expect(holds(pixel, "w3 = RT_WIDE(g_items, at + 48u)"), "w3 is item words 12 to 15");
    ok &= expect(holds(pixel, "const bool shows_itself = rt_shows_itself(class_, shines, w3.w, w0.y);"),
                 "the surface pass asks it of item word 15 and the item's flags (word 1)");
    ok &= expect(holds(pixel, "const uint shine = (w0.y & kItemSky) != 0u ? 0u : g_items.Load(at + 92u) >> 16u & 255u;") &&
                     holds(pixel, "class_ = rt_surface_class(class_, shows_itself, shine);") &&
                     holds(pixel, "(shows_itself ? kSurfaceEmissive : 0u)"),
                 "its class and its emissive flag follow it; the dome takes no coat");
    ok &= expect(holds(reference, "const bool shows_itself = (g_items.Load(at + 60u) & kLookShowsItself) != 0u;"),
                 "the reference reads the same word");
    // A twin of the two functions over the cases the title, a de-baked wall, a lamp and a coated toy give.
    constexpr std::uint32_t kGloss = 1u, kEmissive = 6u, kPainted = 7u, kBit = 1u << 28u;
    constexpr std::uint32_t kSky = 16u;
    const auto shows_twin = [&](std::uint32_t c, float shines, std::uint32_t index, std::uint32_t flags = 4u) {
        return shines >= 1.0f || c == kEmissive || (index & kBit) != 0u || (flags & kSky) != 0u;
    };
    const auto class_twin = [&](std::uint32_t c, bool showing, std::uint32_t shine) {
        return showing ? (c == kPainted && shine != 0u ? kGloss : kEmissive) : c == kPainted || c == kEmissive ? kGloss : c;
    };
    ok &= expect(shows_twin(kPainted, 0.0f, kBit) && class_twin(kPainted, true, 0u) == kEmissive, "painted sky art shows itself");
    ok &= expect(shows_twin(kPainted, 0.0f, 0u, 4u | kSky) && class_twin(kPainted, true, 0u) == kEmissive,
                 "the far Earth, de-baked but a dome draw, shows itself");
    ok &= expect(!shows_twin(kPainted, 0.0f, 0u) && class_twin(kPainted, false, 0u) == kGloss, "a de-baked painted wall is lit");
    ok &= expect(class_twin(kPainted, true, 40u) == kGloss, "a coated painted toy is gloss under its coat, showing itself");
    return ok;
}

// The water's rings (rt_common.hlsli rt_hit_triangle): each walk that can meet water and hands its triangle on gives the
// ring's number for a hit on a ring, and whatever reads a hit's triangle asks whether it is one before the item's mesh.
bool a_ring_is_never_read_as_the_drawn_mesh() {
    const std::string common = shader("rt_common.hlsli"), shade = shader("rt_shade.hlsli"), transmit = shader("rt_transmit.hlsl");
    bool ok = expect(!common.empty() && !shade.empty() && !transmit.empty(), "the walks are read");
    const std::string named = body(common, "uint rt_hit_triangle(uint instance");
    ok &= expect(holds(named, "return ring < rings.y ? kRingHit | ring : primitive;") && holds(named, "if (table == 0u)"),
                 "an instance among the rings is a ring's hit, any other keeps its triangle, and no table is no ring");
    ok &= expect(constant(common, "kRingHit") == 2147483648.0, "a ring's hit is no triangle number");
    const std::string corners = body(common, "bool triangle_corners_eye(");
    ok &= expect(corners.find("if (arena >= kMeshNone || (triangle_ & kRingHit) != 0u) {\n        return false;") < corners.find("triangle_corners(first") &&
                     holds(shader("rt_frame.hlsli"), "static const uint kVisRingHit = 1u << 31u;"),
                 "the clear layer's word for a pixel on the rings (its bit is a ring hit's) reads no triangle either");
    ok &= expect(holds(body(shade, "bool rt_water_nearest("), "triangle_ = found ? rt_hit_triangle(instance, triangle_) : 0u;"),
                 "the nearest water names its ring");
    const std::string met = body(shade, "RtShellsMet rt_look_shells_met(");
    ok &= expect(holds(met, "w_instance = query.CandidateInstanceIndex();") &&
                     holds(met, "if (s.water) {\n        s.w_triangle = rt_hit_triangle(w_instance, s.w_triangle);"),
                 "the water a look's one walk finds names its ring");
    ok &= expect(holds(body(common, "float3 let_through_from("), "caustic_there(caustic_item, rt_hit_triangle(caustic_instance, caustic_triangle)"),
                 "the water a light passes names its ring");
    ok &= expect(holds(body(transmit, "bool own_face("), "triangle_ = rt_hit_triangle(query.CommittedInstanceIndex(), query.CommittedPrimitiveIndex());"),
                 "a body's own face names its ring");
    for (const char* reader : {"void rt_hit_read(", "void rt_hit_read_shape("}) {
        const std::string text = body(shade, reader);
        const std::size_t asked = text.find("if (rt_ring_hit(triangle_)) {"), mesh = text.find("} else if (w0.z < kMeshNone) {");
        ok &= expect(asked != std::string::npos && mesh != std::string::npos && asked < mesh && text.find("rt_hit_face(") > mesh,
                     "a hit's reader asks for a ring first");
    }
    const std::string caustic = body(common, "float caustic_there(");
    const std::size_t asked = caustic.find("if (ring) {");
    ok &= expect(asked != std::string::npos && asked < caustic.find("triangle_corners("), "the caustic asks for a ring before the mesh's corners");
    return ok;
}

// The value `<ray>.<field> = <value>;` gives, from `at` on; empty where there is none.
std::string assigned(const std::string& text, const std::string& field, std::size_t& at) {
    const std::string marker = field + " = ";
    at = text.find(marker, at);
    if (at == std::string::npos) {
        return {};
    }
    at += marker.size();
    return text.substr(at, text.find(';', at) - at);
}

// The rays of `text` whose start is a variable and whose function does not first leave where the end is not past it.
std::vector<std::string> unchecked_rays(const std::string& text, std::size_t& checked) {
    std::vector<std::string> out;
    for (std::size_t at = 0;;) {
        const std::string from = assigned(text, ".TMin", at);
        if (at == std::string::npos) {
            return out;
        }
        if (!from.empty() && std::isdigit(static_cast<unsigned char>(from[0])) != 0) {
            continue;
        }
        std::size_t end_at = at;
        const std::string to = assigned(text, ".TMax", end_at);
        const std::size_t function = text.rfind("\n}", at);
        const std::string before = text.substr(function == std::string::npos ? 0u : function, at - (function == std::string::npos ? 0u : function));
        if (before.find("if (!(" + to + " > " + from + "))") == std::string::npos) {
            out.push_back(from + " to " + to);
        } else {
            ++checked;
        }
    }
}

bool no_ray_starts_past_its_end() {
    bool ok = true;
    std::size_t checked = 0;
    for (const char* folder : {"/runtime/shaders/rt", "/runtime/shaders/water"}) {
        for (const auto& entry : std::filesystem::directory_iterator(g_root + folder)) {
            std::ifstream in(entry.path(), std::ios::binary);
            std::ostringstream read;
            read << in.rdbuf();
            std::string text = read.str();
            std::erase(text, '\r');
            for (const std::string& ray : unchecked_rays(text, checked)) {
                const std::string message = entry.path().filename().string() + ": a ray from " + ray + " is traced without a check that it ends past its start";
                ok &= expect(false, message.c_str());
            }
        }
    }
    ok &= expect(checked >= 2u, "the rays that start at a variable are found");
    std::size_t none = 0;
    ok &= expect(unchecked_rays("float f() {\n    ray.TMin = near_;\n    ray.TMax = far_;\n}\n", none).size() == 1u, "an unchecked ray is named");
    return ok;
}

// The clear layer's refraction (rt_transmit.hlsl): which build writes a pixel is told apart (transmit_kind) before the
// loop that traces it. Inside the loop, a pixel with no clear surface paid the loop's set-up: 9.7 ms of transmit a frame
// over Sand Clock on Apple's M6 at 2560x1440. A twin of transmit_kind over every class, the eye above and under water:
// each pixel is traced by one build alone (transmit 1, transmit_under 2, transmit_glass 3), cleared where no class
// refracts, and a pixel of another build's left alone.
bool transmit_tells_its_pixels_apart_first() {
    const std::string text = shader("rt_transmit.hlsl");
    bool ok = expect(!text.empty(), "rt_transmit.hlsl is read");
    const std::string kind = body(text, "uint transmit_kind(uint3 id)");
    ok &= expect(holds(kind, "kind = kTransmitClear;\n        if (g_pass.x != 0u && g_guide.Load(here).a != 0.0f && item != 0u) {"),
                 "no clear surface: T cleared");
    ok &= expect(holds(kind, "const bool refracts = klass == kClassWater || klass == kClassWaterFoam || klass == kClassGlass;") &&
                     holds(kind, "const bool from_under = klass == kClassWater && (g_more.z & 4096u) != 0u;"),
                 "water, falls and glass refract; water seen from under it by the frame's flag");
    ok &= expect(holds(kind, "#if RT_TRANSMIT_PIXELS == 3\n            kind = klass == kClassGlass ? kTransmitTraced : kTransmitNone;") &&
                     holds(kind, "#elif RT_TRANSMIT_PIXELS == 2\n            kind = !refracts ? kTransmitClear : from_under ? kTransmitTraced : kTransmitNone;") &&
                     holds(kind, "kind = klass == kClassGlass || from_under ? kTransmitNone : refracts ? kTransmitTraced : kTransmitClear;\n#else\n"
                                 "            kind = refracts ? kTransmitTraced : kTransmitClear;"),
                 "each build's pixels (the twin's rules below)");
    ok &= expect(kind.find("return ") == kind.rfind("return "), "one exit (each early return is another OpSwitch)");
    const std::string pixel = body(text, "void transmit_pixel(uint3 id, bool lone)");
    ok &= expect(holds(pixel, "#if RT_TRANSMIT_PIXELS == 3\n    const uint klass = kClassGlass;"),
                 "the glass build's class is a constant (read from the item, it traced Freezeflame's ice 3.5 times slower)");
    ok &= expect(!holds(pixel, "transmit_kind("), "a traced pixel is not told apart again inside the loop");
    const std::string main_ = body(text, "void main(uint3 thread : SV_DispatchThreadID)");
    const std::size_t told = main_.find("const bool mine = transmit_take(id, width, height);");
    const std::size_t loop = main_.find("[loop] for (uint n = (traced & 1u) != 0u ? 0u : 1u; n < ((traced & 2u) != 0u ? 2u : 1u); ++n) {");
    ok &= expect(told != std::string::npos && loop != std::string::npos && told < loop, "told apart before the loop, which runs for the traced alone");
    ok &= expect(holds(main_, "if (also) {\n        theirs = transmit_take(partner, width, height);") &&
                     holds(body(text, "bool transmit_take(uint3 px, uint width, uint height)"),
                           "const uint kind = transmit_kind(px);\n    if (kind == kTransmitClear) {\n        g_out[px.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);"),
                 "a cleared pixel is written before the loop, its partner's where it is lone");
    ok &= expect(main_.find("transmit_pixel(") != std::string::npos && main_.find("transmit_pixel(") == main_.rfind("transmit_pixel("),
                 "one call: the body inlined once");
    // The twin: 0 none, 1 cleared, 2 traced.
    constexpr std::uint32_t kGlass = 3u, kWater = 9u, kFoam = 10u;
    const auto twin = [](int build, std::uint32_t klass, bool under) -> int {
        if (build == 3 && klass != kGlass) {
            return 0;
        }
        if (build == 1 && klass == kGlass) {
            return 0;
        }
        if (klass != kWater && klass != kFoam && klass != kGlass) {
            return 1;
        }
        const bool from_under = klass == kWater && under;
        if ((build == 2 && !from_under) || (build == 1 && from_under)) {
            return 0;
        }
        return 2;
    };
    for (std::uint32_t klass = 0u; klass <= 12u; ++klass) {
        for (const bool under : {false, true}) {
            int traced = 0, cleared = 0;
            for (const int build : {1, 2, 3}) {
                if (build == 2 && !under) {
                    continue;  // the walk dispatches transmit_under only with the eye under water
                }
                traced += twin(build, klass, under) == 2 ? 1 : 0;
                cleared += twin(build, klass, under) == 1 ? 1 : 0;
            }
            const bool refracts = klass == kWater || klass == kFoam || klass == kGlass;
            ok &= expect(refracts ? traced == 1 && cleared == 0 : traced == 0 && cleared >= 1,
                         "each refracting pixel traced by one build, every other cleared");
        }
    }
    return ok;
}

// A look's leg walks the blended instances once (rt_shade.hlsli rt_look_shells_met): its shells and, where the leg
// asks for it, its nearest water face by rt_water_nearest's own test, the shells' walk cut short only when no water is
// wanted. Walked once for the shells and again for the water, Freezeflame's clear pass took 48 ms a frame on Apple's
// M6 at 2560x1440, 42 in one walk.
bool a_look_walks_the_blended_once() {
    const std::string text = shader("rt_shade.hlsli");
    bool ok = expect(!text.empty(), "rt_shade.hlsli is read");
    const std::string met = body(text, "RtShellsMet rt_look_shells_met(float3 origin, float3 dir, float to_t, bool water_wanted, float water_from)");
    ok &= expect(holds(met, "if (water_wanted && at_t >= water_from && at_t < s.w_t && rt_water_candidate(item, origin, dir, at_t)) {"),
                 "the nearest water face by rt_water_nearest's test, from its start");
    ok &= expect(holds(met, "if (++s.n == kLookShellsMost && !water_wanted) {\n            query.Abort();"),
                 "the walk stops at the shells' most only where no water is wanted");
    ok &= expect(holds(body(text, "bool rt_water_nearest(float3 origin"), "if (!rt_water_candidate(candidate, origin, dir, at_t)) {"),
                 "rt_water_nearest takes the same faces");
    const std::string look = body(text, "RtLook rt_look(float3 from");
    ok &= expect(holds(look, "shells = rt_look_shells_met(origin, dir, met ? t : leg_reach, water_wanted, leg == 0u ? kWaterLayer : 0.0f);") &&
                     holds(look, "water_ = water_known ? shells.water"),
                 "the leg's water is the shells' walk's where it asked for it");
    return ok;
}

// E2E P1-4: a cutout's ray asks the cook's states before its alpha map (rt_common.hlsli cutout_there, item word 28): on a
// back end whose structures take no micromap (Metal; Direct3D 12 at Shader Model 6.6) every hit on a leaf read its map.
// The states are read first, through the coordinate the cook baked them on (none where a block moves it), and decide
// OPAQUE and TRANSPARENT micro-triangles alone; the reading's bits are omm_bake.rs's layout (a twin over a built
// triangle); the item row is 32 words on both sides.
bool the_cooks_cutout_states_answer_first() {
    const std::string common = shader("rt_common.hlsli");
    const std::string frame = shader("rt_frame.hlsli");
    std::ifstream walk_in(g_root + "/runtime/src/render/core/rt_walk.h", std::ios::binary);
    std::ostringstream walk_text;
    walk_text << walk_in.rdbuf();
    const std::string walk = walk_text.str();
    bool ok = expect(!common.empty() && !frame.empty() && !walk.empty(), "rt_common.hlsli, rt_frame.hlsli and rt_walk.h are read");
    ok &= expect(constant(frame, "kItemBytes") == 128.0 && holds(walk, "inline constexpr std::size_t kRtItemWords = 32u;"),
                 "an item is 32 words, 128 bytes, on both sides");
    const std::string there = body(common, "bool cutout_there(uint item, uint triangle_, float2 where_, float3 at_eye)");
    const std::size_t asks = there.find("const uint state = cutout_state(arena, base + states, triangle_, where_);");
    const std::size_t reads = there.find(".SampleLevel(");
    ok &= expect(asks != std::string::npos && reads != std::string::npos && asks < reads, "the states are asked before the map is read");
    ok &= expect(holds(there, "const uint states = g_items.Load(at + 112u);"), "the states are item word 28");
    ok &= expect(holds(there, "if (states != 0u && (block == 0u || (g_items.Load(block + 12u) & kCoordBase) == 0u)) {"),
                 "never where a block moves the map's coordinate");
    ok &= expect(holds(there, "if (state == kCutoutOpaque || state == kCutoutTransparent) {") &&
                     holds(there, "return state == kCutoutOpaque;"),
                 "the decided states alone answer; an unknown one reads the map");
    ok &= expect(constant(common, "kCutoutStatesLevel") == 4.0 && constant(common, "kCutoutStatesBytes") == 64.0 &&
                     constant(common, "kCutoutOpaque") == 1.0 && constant(common, "kCutoutTransparent") == 0.0,
                 "level 4, 64 bytes a triangle, OPAQUE 1, TRANSPARENT 0 (omm_bake.rs)");
    const std::string state = body(common, "uint cutout_state(uint arena, uint states_from_1, uint triangle_, float2 where_)");
    ok &= expect(holds(state, "const uint byte_ = states_from_1 - 1u + triangle_ * kCutoutStatesBytes + (micro >> 2u);") &&
                     holds(state, "return (arena_word(arena, byte_ & ~3u) >> ((byte_ & 3u) * 8u + (micro & 3u) * 2u)) & 3u;"),
                 "a micro-triangle's two bits, four to a byte from its lowest, bytes little-endian in a word");
    // The twin: two triangles' states laid as omm_bake.rs lays them (state s of micro-triangle m at byte m / 4, bits
    // 2 (m % 4)), read back through words as the shader reads them, at an odd first byte.
    std::uint8_t arena[4 + 2 * 64 + 4]{};
    const std::uint32_t first = 4u;
    const auto state_of = [](std::uint32_t t, std::uint32_t m) { return (m * 7u + t * 3u) % 5u == 0u ? 3u : (m + t) % 2u; };
    for (std::uint32_t t = 0; t < 2u; ++t) {
        for (std::uint32_t m = 0; m < 256u; ++m) {
            arena[first + t * 64u + m / 4u] |= static_cast<std::uint8_t>(state_of(t, m) << (2u * (m % 4u)));
        }
    }
    const auto word_at = [&](std::uint32_t byte) {
        return std::uint32_t{arena[byte]} | std::uint32_t{arena[byte + 1u]} << 8u | std::uint32_t{arena[byte + 2u]} << 16u |
               std::uint32_t{arena[byte + 3u]} << 24u;
    };
    bool twin = true;
    for (std::uint32_t t = 0; t < 2u; ++t) {
        for (std::uint32_t m = 0; m < 256u; ++m) {
            const std::uint32_t byte = first + 1u - 1u + t * 64u + (m >> 2u);
            twin &= ((word_at(byte & ~3u) >> ((byte & 3u) * 8u + (m & 3u) * 2u)) & 3u) == state_of(t, m);
        }
    }
    ok &= expect(twin, "every micro-triangle's state reads back as laid");
    return ok;
}

// E2E P1-7: a map is read at its footprint's level, never finer. The item's bias (word 27) is 0 to 15 over the
// footprint, the Wii's negative biases taken to 0 on the CPU (rt_glue.cpp rt_map_bias) and refused again in the shader;
// a sampler that reads its first level only is kept there for a warped draw alone (its coordinate has no footprint).
// A secondary hit (a mirror's, a bounce's) reads its map with kRtHitTaps reads along the footprint's longer axis, not
// one: Good Egg's rock and grass shimmered in reflections.
bool maps_are_read_at_their_footprint() {
    const std::string common = shader("rt_common.hlsli");
    const std::string shade = shader("rt_shade.hlsli");
    std::ifstream glue_in(g_root + "/runtime/src/render/core/rt_glue.cpp", std::ios::binary);
    std::ostringstream glue_text;
    glue_text << glue_in.rdbuf();
    const std::string glue = glue_text.str();
    bool ok = expect(!common.empty() && !shade.empty() && !glue.empty(), "rt_common.hlsli, rt_shade.hlsli and rt_glue.cpp are read");
    ok &= expect(constant(shade, "kRtHitTaps") >= 4.0, "a secondary hit reads its map with at least four reads");
    ok &= expect(holds(body(shade, "RtPaint rt_paint(uint at, RtMaterial m, RtFace face, float4 steps)"), "own_steps, kRtHitTaps);"), "rt_paint reads with kRtHitTaps");
    ok &= expect(holds(body(common, "float rt_map_bias(uint at_item)"),
                       "return bias == kRtFirstLevelBias ? bias : bias == bias && bias > 0.0f && bias < 16.0f ? bias : 0.0f;"),
                 "the shader takes 0 to 15 alone, or the first-level mark");
    const std::string cpu = body(glue, "float rt_map_bias(core::Registries& registries, const NebulaFrameItem& item, std::uint32_t texture, float lines, bool warped)");
    ok &= expect(holds(cpu, "return warped ? kRtFirstLevelBias : 0.0f;") && holds(cpu, "return std::clamp(bias, 0.0f, 15.0f);"),
                 "the CPU forces the first level on a warped draw alone and never biases under 0");
    return ok;
}

// Every draw a ray meets has its maps, whatever the raster did with it: the two places that read a draw's table walk it
// first (rt_draw_maps.h; the walk itself on the registries' tables: gpu_sampler_tests.cpp), and no class of draw is left out.
bool every_traced_draw_has_its_maps() {
    std::ifstream glue_in(g_root + "/runtime/src/render/core/rt_glue.cpp", std::ios::binary);
    std::ostringstream glue_text;
    glue_text << glue_in.rdbuf();
    const std::string glue = glue_text.str();
    const std::string sprites = body(glue, "void RenderCore::rt_mirror_sprites(");
    const std::size_t items_at = glue.find(" RenderCore::rt_scene_items(");
    bool ok = expect(!sprites.empty() && items_at != std::string::npos, "rt_mirror_sprites and rt_scene_items are read");
    const std::size_t sprite_walk = sprites.find("core::rt_walked_table(registries_, item.textures, renderer_.bindless(), false, walk_table);");
    ok &= expect(sprite_walk != std::string::npos && sprite_walk < sprites.find("core::rt_table_map(maps, slot, kRtMapIndex, kRtNoMap)") &&
                     sprites.find("list_pairs") == std::string::npos,
                 "a mirrored particle's table is walked before its maps are read");
    if (items_at != std::string::npos) {
        const std::size_t walk = glue.find("core::rt_walked_table(registries_, item.textures, renderer_.bindless(), clear_layer,", items_at);
        const std::size_t map = glue.find("draw_map_of(registries_, item, drawn_material)", items_at);
        const std::size_t site = glue.find("site_maps.list_pairs", items_at);
        const std::size_t record = glue.find("rt_record_of(registries_, item, material", items_at);
        ok &= expect(walk != std::string::npos && map != std::string::npos && site != std::string::npos && record != std::string::npos && walk < map &&
                         walk < site && walk < record,
                     "a traced draw's table is walked before its map, a code-drawn part's or its surface record is read");
    }
    return ok;
}

// E2E P0-6: a stage between two wide suns across from each other (Melty Molten's lava) lights every surface by the one it
// faces (rt_frame.hlsli rt_sun_about): by one alone, the ground Mario starts on there had its back to it and took none.
// No surface's shading reads g_sun.xyz itself; the air alone does, and the filter's width, the same either way.
bool every_surface_takes_the_sun_it_faces() {
    const std::string frame = shader("rt_frame.hlsli");
    std::ifstream walk_in(g_root + "/runtime/src/render/core/rt_walk.h", std::ios::binary);
    std::ostringstream walk_text;
    walk_text << walk_in.rdbuf();
    const std::string walk = walk_text.str();
    bool ok = expect(holds(frame, "static const uint kSunBothWays = 1u << 23u;") && holds(walk, "kRtSunBothWays = 1u << 23u;"), "one bit on both sides");
    // The frame word's (g_more.z) named bits are each their own, over the files that name them: on bit 22 the flag was
    // rt_tone.hlsli's kRtSceneLinear too, and Melty Molten's picture went to the target without its display curve.
    const std::string named = frame + shader("rt_tone.hlsli") + shader("rt_common.hlsli") + walk;
    const std::string_view names[] = {"kSunBothWays", "kRtSceneLinear", "kRtSceneWide", "kRtToneOpen", "kRtCountItems", "kRtFarGlow", "kRtUnderWater", "kRtLandingCue", "kRtNoGlowLight", "kRtLongGap"};
    std::set<unsigned long> bits;
    for (const std::string_view name : names) {
        const std::string head = std::string(name) + " = 1u << ";
        const std::size_t at = named.find(head);
        ok &= expect(at != std::string::npos, (std::string(name) + " is a bit").c_str());
        if (at != std::string::npos) {
            const unsigned long bit = std::strtoul(named.c_str() + at + head.size(), nullptr, 10);
            ok &= expect(bits.insert(bit).second && (bit < 16u || bit > 18u), (std::string(name) + ": a bit of its own, not the view's 16 to 18").c_str());
        }
    }
    ok &= expect(holds(body(frame, "float3 rt_sun_about(float3 n)"),
                       "return (g_more.z & kSunBothWays) != 0u && dot(g_sun.xyz, n) < 0.0f ? -g_sun.xyz : g_sun.xyz;"),
                 "the one on the surface's side; with one sun, that one");
    for (const char* file : {"rt_sun.hlsl", "rt_apply.hlsl", "rt_clear.hlsl", "rt_reflect_out.hlsl", "rt_reference.hlsl", "rt_reference_paths.hlsli",
                             "rt_shade.hlsli", "rt_surface.hlsl", "rt_transmit.hlsl"}) {
        const std::string text = shader(file);
        ok &= expect(holds(text, "rt_sun_about(") && !holds(text, "g_sun.xyz"), (std::string(file) + ": its surfaces by the sun they face").c_str());
    }
    return ok;
}

}  // namespace

// A settled pixel keeps its own value in the lamps' light over space: rt_lights_space.hlsl answers it before any tap
// is read (its noise at the step's reach at most kSettled of its light, a small share), and the raw-signals copy before
// that; no blur is laid on light the average over time already holds.
bool a_settled_light_keeps_its_detail() {
    const std::string text = body(shader("rt_lights_space.hlsl"), "void main(uint3 id");
    const size_t settled = text.find("if (unsure <= kSettled * bright) {"), taps = text.find("for (int y = -2; y <= 2; ++y)"),
                 raw = text.find("(g_more.z & 2048u) != 0u");
    const double share = constant(shader("rt_lights_space.hlsl"), "kSettled");
    return expect(settled != std::string::npos && taps != std::string::npos && raw != std::string::npos && raw < settled && settled < taps &&
                      share > 0.0 && share <= 0.005,
                  "rt_lights_space.hlsl: a settled pixel (its noise at most a few thousandths of its light: 0.02 left a speckle) keeps its value before any tap");
}

// The lamps' and the bounce light's noise as the steps over space are told it (gold6 D-1): the colour's variance (each channel's by its share
// of the luminance: never under the luminance's, more where the hue changes at one brightness), over the root of the frames (the reused
// rays are not that many draws), over the root of each step; the taps by the colour's distance as well, facing within kSpaceFacing; the
// highlights and the mirrors told their noise the same way. A twin: a red light then a blue one of one luminance is noise to the colour's
// variance and none to the luminance's. Planted: the luminance's moments, the frames whole, the step whole, kSettled 0.02.
bool the_lights_noise_is_told_whole() {
    const std::string time = shader("rt_lights_time.hlsl"), variance = shader("rt_lights_variance.hlsl"), space = shader("rt_lights_space.hlsl");
    const std::string spec = shader("rt_spec_space.hlsl"), mirrors = shader("rt_reflect_space.hlsl");
    bool ok = expect(holds(time, "float2(bright, raw_square)") && !holds(time, "float2(bright, bright * bright)") &&
                         holds(time, "const float raw_square = dot(raw * raw, kLuminance);") && holds(time, "about.spread = sqrt(about.spread * about.spread + hue_more);"),
                     "rt_lights_time.hlsl: the colour's second moment, and its spread about the pixel in hue");
    ok &= expect(holds(variance, "const float over_time = max(m.g - dot(average.rba * average.rba, kLuminance), 0.0f);") &&
                     holds(variance, ": over_time) * rsqrt(count);") && !holds(variance, "over_time) / count"),
                 "rt_lights_variance.hlsl: the colour's variance over the root of the frames");
    ok &= expect(holds(space, "unsure = max(g_deviation.Load(int3(pixel, 0)), 0.0f) * rsqrt(float(g_pass.y));") &&
                     holds(space, "const float like = 1.0f / (4.0f * unsure + 0.02f * bright + 0.005f);") &&
                     holds(space, "max(abs(dot(value, kLuminance) - bright), 0.5f * length(value - centre.rba))") &&
                     holds(space, "if (faces < kSpaceFacing) {") && holds(space, "for (int twice = 0; twice < 4; ++twice)") && constant(space, "kSpaceFacing") == 0.88,
                 "rt_lights_space.hlsl: each step's noise over the root of its spacing, the taps by colour, cos^16 within 28 degrees");
    ok &= expect(constant(spec, "kSettled") <= 0.005 && holds(spec, "like = 1.0f / (kEdge * left + 0.02f * bright + 0.003f)") &&
                     holds(spec, "0.5f * length(value - centre.rgb)") && holds(spec, "about.y * rsqrt(max(frames * 0.25f, 1.0f)) * rsqrt(float(level))") &&
                     holds(spec, "const int level = max(int(g_pass.y), 1);") && holds(spec, "? 2 : 1) * level;"),
                 "rt_spec_space.hlsl: the highlights' noise told whole, the taps by colour, each step's noise over the root of its spacing and its "
                 "taps that far apart");
    // The highlights' history is short where the steps over space take their grain: 6 and 24 frames trailed a moving highlight
    // (the gold rings, 12-21). Planted: 6 and 24.
    ok &= expect(constant(time, "kSpecSharpFrames") <= 3.0 && constant(time, "kSpecRoughFrames") <= 8.0 && constant(time, "kSpecRough") == 0.5,
                 "rt_lights_time.hlsl: the highlights held 3 frames on a mirror, 8 on a rough face");
    ok &= expect(constant(mirrors, "kSettled") <= 0.005 && holds(mirrors, "left = max(behind.b, 0.0f) * rsqrt(max(held * 0.25f, 1.0f));") &&
                     !holds(mirrors, "sqrt(held * float(step_))"),
                 "rt_reflect_space.hlsl: the mirrors' noise at every step alike");
    // The twin: frames alternating red (1, 0, 0) / 0.2126 and blue (0, 0, 1) / 0.0722 at luminance 1, and a grey pair 0.8 / 1.2 for scale.
    const double w[3] = {0.2126, 0.7152, 0.0722};
    const auto variances = [&](const double a[3], const double b[3], double& luminance, double& colour) {
        double la = 0.0, lb = 0.0, second = 0.0, mean_sq = 0.0;
        for (int c = 0; c < 3; ++c) {
            la += w[c] * a[c];
            lb += w[c] * b[c];
            second += w[c] * 0.5 * (a[c] * a[c] + b[c] * b[c]);
            mean_sq += w[c] * 0.25 * (a[c] + b[c]) * (a[c] + b[c]);
        }
        luminance = 0.5 * (la * la + lb * lb) - 0.25 * (la + lb) * (la + lb);
        colour = second - mean_sq;
    };
    const double red[3] = {1.0 / 0.2126, 0.0, 0.0}, blue[3] = {0.0, 0.0, 1.0 / 0.0722}, dim[3] = {0.8, 0.8, 0.8}, bright[3] = {1.2, 1.2, 1.2};
    double hue_lum = 0.0, hue_colour = 0.0, grey_lum = 0.0, grey_colour = 0.0;
    variances(red, blue, hue_lum, hue_colour);
    variances(dim, bright, grey_lum, grey_colour);
    ok &= expect(std::abs(hue_lum) < 1e-9 && hue_colour > 1.0, "a change of hue at one brightness: no noise to the luminance, much to the colour");
    ok &= expect(std::abs(grey_colour - grey_lum) < 1e-9 && grey_lum > 0.0, "grey noise: the colour's variance is the luminance's");
    // The bounce light's and the near field's (gold6 D-5): moving by the surface's and the eye's own move, not the upscaler's jitter; the
    // near light held in colour as well as brightness; its upsample over five by five. Planted: the jitter counted, the 3 x 3 tent.
    const std::string indirect = shader("rt_indirect.hlsl"), near_time = shader("rt_near_time.hlsl"), up = shader("rt_indirect_up.hlsl");
    ok &= expect(holds(indirect, "const float2 jitter = float2((g_ray.y - g_ray_before.y) / g_ray_before.x, (g_ray.w - g_ray_before.w) / g_ray_before.z);") &&
                     holds(indirect, "saturate((length(motion.xy - jitter) - 0.25f) / 0.75f)"),
                 "rt_indirect.hlsl: a still picture is still under the upscaler's jitter");
    ok &= expect(holds(near_time, "light_held = clamp(light_held, hue_mean - hue_reach, hue_mean + hue_reach);") && constant(near_time, "kHueHold") == 1.5,
                 "rt_near_time.hlsl: the near light's history held in colour");
    ok &= expect(holds(up, "for (int y = -2; y <= 2; ++y)") && holds(up, "kBinomial[abs(x)] * kBinomial[abs(y)]") && holds(up, "kTile = kGroupSide + 4;") &&
                     holds(up, "near_seen((int(local.y) + 2) * kTile + int(local.x) + 2, guide, normal)"),
                 "rt_indirect_up.hlsl: the near field over five by five, its tile two around");
    // The jitter as the camera terms give it: a point under a still eye lands (ray_now.y - ray_before.y) / step pixels off.
    const double step = 0.0011, now_off = -0.7 + 0.3 * step, before_off = -0.7 - 0.2 * step, pixel = 917.5;
    const double seen_before = (pixel * step + now_off - before_off) / step;
    ok &= expect(std::abs((seen_before - pixel) - (now_off - before_off) / step) < 1e-9 && std::abs((now_off - before_off) / step - 0.5) < 1e-9,
                 "a still point's motion is the jitter's difference");
    return ok;
}

// The mirrors' steps over space read their taps from the group's own tile (rt_reflect_space.hlsl): for every pixel of a
// group, at every step, each tap's element is the one the fill wrote from that tap's pixel, the fill writes every element once, and the
// tile holds the widest step. Planted: the margin of one step's taps under the next step's.
bool a_groups_taps_are_its_tiles() {
    bool ok = true;
    const auto reads_right = [](int step, int reach_made, int most) {
        const int margin = 2 * reach_made, side = 16 + 2 * margin;
        std::vector<int> written(static_cast<std::size_t>(std::max(side * side, 1)), 0);
        if (side * side > most) {
            return false;
        }
        for (int flat = 0; flat < 256; ++flat) {
            for (int e = flat; e < side * side; e += 256) {
                ++written[static_cast<std::size_t>(e)];
            }
        }
        bool right = std::all_of(written.begin(), written.end(), [](int n) { return n == 1; });
        for (int py = 0; py < 16; ++py) {
            for (int px = 0; px < 16; ++px) {
                const int here = (py + margin) * side + px + margin;
                for (int y = -2; y <= 2; ++y) {
                    for (int x = -2; x <= 2; ++x) {
                        const int e = here + (y * side + x) * step;
                        right &= e >= 0 && e < side * side && e % side - margin == px + x * step && e / side - margin == py + y * step;
                    }
                }
            }
        }
        return right;
    };
    const struct {
        const char* file;
        const char* margin;
        int widest, most;
    } passes[] = {{"rt_reflect_space.hlsl", "const int margin = int(s_most) * step_, side = kGroupSide + 2 * margin;", 2, 24 * 24},
                  {"rt_lights_space.hlsl", "const int margin = 2 * step_, side = kGroupSide + 2 * margin;", 2, 24 * 24}};
    for (const auto& pass : passes) {
        const std::string text = shader(pass.file);
        ok &= expect(holds(text, pass.margin) && holds(text, "const int e = here + (y * side + x) * step_;") &&
                         holds(text, "for (int e = int(flat); e < side * side; e += kGroupThreads)") &&
                         holds(text, "const int here = (int(local.y) + margin) * side + int(local.x) + margin;") &&
                         holds(text, "const int2 at = clamp(corner + int2(e % side, e / side)") && holds(text, "kGroupSide = 16,"),
                     pass.file);
        for (int step = 1; step <= pass.widest; step *= 2) {
            ok &= expect(reads_right(step, step, pass.most), "every tap is its pixel's element, inside the tile");
        }
        ok &= expect(!reads_right(2, 1, pass.most) && !reads_right(2 * pass.widest, 2 * pass.widest, pass.most), "a margin too small, or a step too wide, is told");
    }
    const std::string lights = shader("rt_lights_space.hlsl"), mirrors = shader("rt_reflect_space.hlsl");
    // Every tap of the five by five is taken: the thirteen of its diamond left a grain on the Observatory's lamp-lit metal (12-19).
    const auto whole_square = [](const std::string& text) { return !holds(text, "abs(x) + abs(y) >") && holds(text, "x == 0 && y == 0"); };
    for (const std::string& text : {lights, mirrors, shader("rt_spec_space.hlsl")}) {
        std::string planted = text;
        const size_t at = planted.find("x == 0 && y == 0");
        ok &= expect(whole_square(text), "a filter of five by five takes every tap");
        ok &= expect(at != std::string::npos && !whole_square(planted.insert(at, "abs(x) + abs(y) > 2 || ")), "a filter that takes its diamond alone is told");
    }
    ok &= expect(holds(lights, "kTileMost = (kGroupSide + 4 * kWidestKept) * (kGroupSide + 4 * kWidestKept)") && constant(lights, "kWidestKept") == 2.0 &&
                     holds(lights, "const bool kept = step_ <= kWidestKept;") && holds(lights, "if (kept && s_wanted != 0u) {"),
                 "rt_lights_space.hlsl: the widest step reads the images, not a tile that does not hold its taps");
    // The reflections' tile reaches as far as the widest taps any pixel of the group takes: told before the tile is read.
    ok &= expect(holds(mirrors, "InterlockedMax(s_most, most);") && holds(mirrors, "uint most = 2u;") && holds(mirrors, "most = uint(max(reached, 0));") &&
                     mirrors.find("InterlockedMax(s_most, most);") < mirrors.find("const int margin = int(s_most) * step_"),
                 "rt_reflect_space.hlsl: the group's widest taps set the tile's margin");
    return ok && expect(holds(mirrors, "kTileMost = (kGroupSide + 8) * (kGroupSide + 8)"), "the tile's size");
}

// The walk dispatches the groups a pass's own size asks for (rt_walk.h kRtNodes' grid against the shader's numthreads): a group of 16 x 16
// on a grid of 8 x 8 runs every pixel four times over, one of 8 x 8 on a grid of 16 x 16 leaves three quarters of the picture unwritten.
// Planted: each grid taken for the other. And the filters over time read their five by five from the group's tile: each tap's element is
// the one the fill wrote from that tap's pixel, each element written once; planted: a margin of one.
bool a_passes_groups_are_its_grids() {
    std::ifstream in(g_root + "/runtime/src/render/core/rt_walk.h", std::ios::binary);
    std::string walk((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto side_of = [](const std::string& text) {
        const std::size_t at = text.find("[numthreads(");
        if (at == std::string::npos) {
            return 0;
        }
        const std::string size = text.substr(at + 12u, text.find(')', at) - at - 12u);
        // In numbers: Metal's translation (tools/dev/translate_rt_shaders_msl.py threads_of) reads them from the source and refuses a name.
        // The name the pass counts by is the same number.
        const bool named = holds(text, "kGroupSide = "), sixteen = holds(text, "kGroupSide = 16,") || holds(text, "kGroupSide = 16;") || holds(text, "kGroupSide = 16u,");
        return size == "16, 16, 1" && (!named || sixteen) ? 16 : size == "8, 8, 1" && !named ? 8 : 0;
    };
    const std::string in_numbers = "static const int kGroupSide = 16;\n[numthreads(16, 16, 1)]";
    if (!expect(side_of(in_numbers) == 16 && side_of("static const int kGroupSide = 16;\n[numthreads(kGroupSide, kGroupSide, 1)]") == 0 &&
                    side_of("static const int kGroupSide = 8;\n[numthreads(16, 16, 1)]") == 0,
                "a group's size is told in numbers, and a name or another number beside it is refused")) {
        return false;
    }
    int nodes = 0, wide = 0, wrong = 0, told = 0;
    for (std::size_t at = walk.find("{RtShader::"); at != std::string::npos; at = walk.find("{RtShader::", at + 1u)) {
        const std::size_t end = walk.find(',', at), grid_at = walk.find("RtGrid::", at), next = walk.find("{RtShader::", at + 1u);
        if (grid_at == std::string::npos || (next != std::string::npos && grid_at > next)) {
            continue;
        }
        const std::string grid = walk.substr(grid_at + 8u, walk.find_first_of(",}", grid_at) - grid_at - 8u);
        const int asked = grid == "Tiles" || grid == "HalfTiles" ? 16 : grid == "Pixels" || grid == "Half" ? 8 : 0;
        if (asked == 0) {
            continue;
        }
        std::string file = "rt";
        for (const char c : walk.substr(at + 11u, end - at - 11u)) {
            file += c >= 'A' && c <= 'Z' ? std::string("_") + static_cast<char>(c - 'A' + 'a') : std::string(1u, c);
        }
        file = file == "rt_near_rays" ? "rt_near" : file == "rt_transmit_reference" ? "rt_transmit" : file;  // (the reference's is transmit's own main)
        const int side = side_of(shader((file + ".hlsl").c_str()));
        ++nodes;
        wide += asked == 16 ? 1 : 0;
        wrong += side != asked ? 1 : 0;
        told += side != 24 - asked ? 1 : 0;
        if (side != asked) {
            std::printf("%s: groups of %d on a grid of %d\n", file.c_str(), side, asked);
        }
    }
    bool ok = expect(nodes >= 40 && wide >= 8 && wrong == 0 && told == nodes, "every pass's groups are the size its grid dispatches");
    const auto taps_right = [](int margin) {
        const int side = 20;
        std::vector<int> written(static_cast<std::size_t>(side * side), 0);
        for (int flat = 0; flat < 256; ++flat) {
            for (int e = flat; e < side * side; e += 256) {
                ++written[static_cast<std::size_t>(e)];
            }
        }
        bool right = std::all_of(written.begin(), written.end(), [](int n) { return n == 1; });
        for (int k = 0; k < 256 * 25; ++k) {
            const int px = k / 25 % 16, py = k / 25 / 16, x = k % 5 - 2, y = k % 25 / 5 - 2;
            const int e = (py + 2 + y) * side + px + 2 + x;
            right &= e >= 0 && e < side * side && e % side - margin == px + x && e / side - margin == py + y;
        }
        return right;
    };
    for (const char* file : {"rt_lights_time.hlsl", "rt_near_time.hlsl", "rt_sun_time.hlsl"}) {
        const std::string text = shader(file);
        ok &= expect(holds(text, "kTile = kGroupSide + 4;") && holds(text, "const int2 origin = int2(group.xy) * kGroupSide - 2;") &&
                         holds(text, "for (int e = int(flat); e < kTile * kTile; e += kGroupThreads) {") &&
                         (holds(text, "(int(local.y) + 2 + y) * kTile + int(local.x) + 2 + x") ||
                          (holds(text, "const int here = (int(local.y) + 2) * kTile + int(local.x) + 2;") && holds(text, "const int e = here + y * kTile + x;"))),
                     file);
    }
    return expect(ok && taps_right(2) && !taps_right(1), "a filter over time reads each tap from its own pixel's element");
}

// A lamp's highlight with no history behind it is its surface's mean, not one frame as traced (rt_lights_time.hlsl): the pass
// over space after it has no history to go by yet, and after a cut the Observatory's floor was drawn with a black pinhole wherever the one ray met
// no lamp. The mean gives way to the pixel's own as the history grows, and ends within a quarter of a second.
bool a_new_highlight_is_its_surfaces_mean() {
    const std::string text = shader("rt_lights_time.hlsl");
    const std::string filter = body(text, "float4 spec_over_time(");
    const size_t mean = filter.find("now = lerp(now, about, spec_young("), none = filter.find("if (history.a <= 0.0f) {");
    const double frames = constant(text, "kSpecYoungFrames"), rough = constant(text, "kSpecYoungRough");
    return expect(mean != std::string::npos && none != std::string::npos && mean < none && holds(body(text, "float spec_young("), "1.0f - frames /") &&
                      holds(body(text, "void main(uint3 id"), "spec_about /= taps + 1.0f;") &&
                      holds(body(text, "void main(uint3 id"), "if (near && spec_first > 0.0f &&") &&
                      holds(body(text, "void main(uint3 id"), "(spec_young(spec_kept.a * most_frames() * matched) > 0.0f ||") && frames >= 4.0 && frames <= 15.0 &&
                      rough > 0.0 && rough <= 0.3,
                  "rt_lights_time.hlsl: a highlight with no history takes its surface's mean before it is kept, lit itself or not");
}

// With ray tracing off nothing of it is compiled (TO-PEER 49): rt_backend_d3d12.cpp's passes made ahead are loaded from
// the pipeline cache alone (make_pass's last argument, cached_only, true), a pass not yet begun is not loaded once the set
// is let go, and the cold-pass diagnostic loads none ahead. Compiling them held a cold driver's boot 20.2 s (NEB-N05).
bool ray_tracing_off_compiles_nothing() {
    std::ifstream in(g_root + "/runtime/src/render/rt/rt_backend_d3d12.cpp", std::ios::binary);
    std::ostringstream read;
    read << in.rdbuf();
    const std::string text = body(read.str(), "bool rt_prepare(gpu::Device* device) {");
    const size_t cold = text.find("kRtDiagnoseColdPipelines"), begin = text.find("p.maker.begin("),
                 cancelled = text.find("if (!p.cancelled.load(std::memory_order_acquire)) {", begin),
                 load = text.find("D3D12_PIPELINE_STATE_FLAG_NONE, index, p.pipelines[index], true);", begin);
    return expect(cold != std::string::npos && cold < begin && begin != std::string::npos && cancelled != std::string::npos &&
                      load != std::string::npos && cancelled < load &&
                      text.find("p.pipelines[index], false)") == std::string::npos,
                  "rt_backend_d3d12.cpp: rt_prepare loads its passes from the cache alone, none once let go, none for the cold diagnostic");
}

// A silvered pane's two shares (rt_clear.hlsl): what its face and its silver send back, and the view through by the rest,
// once. Over no silver, a part of it and the most, met head on to grazing, the rest is (1 - F)(1 - s) / (1 - F s): never the
// light twice taken, never more than came.
bool a_silvered_pane_passes_what_it_does_not_mirror() {
    const std::string main_ = body(shader("rt_clear.hlsl"), "void main(uint3 id");
    const std::string pixel = main_.empty() || !holds(main_, "silvered_f") ? shader("rt_clear.hlsl") : main_;
    bool ok = expect(holds(pixel, "f + (1.0f - f) * (1.0f - f) * silver / max(1.0f - f * silver, 1e-3f)") && !holds(pixel, "1.0f - silver;"),
                     "rt_clear.hlsl: the silver takes its share of the view through once, in silvered_f");
    const double most = constant(shader("rt_clear.hlsl"), "kSilver");
    for (const double s : {0.0, 0.3 * most, 0.85 * most, most}) {
        for (const double f : {0.0, 0.02, 0.04, 0.5, 0.95, 1.0}) {
            const double back = s > 0.0 ? f + (1.0 - f) * (1.0 - f) * s / std::max(1.0 - f * s, 1.0e-3) : f;
            const double rest = (1.0 - f) * (1.0 - s) / std::max(1.0 - f * s, 1.0e-3);
            ok &= expect(back >= f - 1.0e-9 && back <= 1.0 + 1.0e-9 && std::abs(1.0 - back - rest) < 1.0e-3, "a silvered pane's shares sum to 1");
        }
    }
    return ok;
}

// The floor's light on a steep bed under water (rt_transmit.hlsl bed_light) by its albedo in linear light: RtHit::base is
// held in the display's encoding (rt_shade.hlsli), and read as it stands a mid grey sent back two and a half times its light.
bool a_beds_fill_is_by_its_linear_colour() {
    const std::string bed = body(shader("rt_transmit.hlsl"), "float3 bed_light(");
    return expect(holds(bed, "return rt_lin(saturate(h.base)) * down") && holds(shader("rt_shade.hlsli"), "h.base = rt_enc(saturate(m.s.albedo));"),
                  "rt_transmit.hlsl bed_light: a bed's encoded colour is decoded before light is sent by it");
}

// A bed under water is shaded by a normal that leans toward the surface (bed_leaned): put in the hit only once the radiance cache and
// the lamps' rays have gone by the bed's own. As it was, bed_light turned the hit's normal itself, before both.
bool a_beds_rays_leave_by_its_own_normal() {
    const std::string text = shader("rt_transmit.hlsl"), lean_ = "last.l.h.ns = bed_leaned(last.l.h.ns, n);";
    const auto in_order = [&](const std::string& t) {
        const std::size_t cache = t.find("rt_sharc_find_drawn(last.l.h.at, last.l.h.ns"), lamp = t.find("rt_grid_one(last.l.h.at, last.l.h.ns,", cache), took = t.find("rt_grid_whole_took(lamps, light, through);", lamp),
                          sun = t.find("rt_hit_sun_way(last.l.h, sun_from, sun_self);", cache), lean = t.find(lean_), shade = t.find("rt_hit_radiance_sun_d(last.l.h,");
        return cache != std::string::npos && sun != std::string::npos && lamp != std::string::npos && took != std::string::npos && lean != std::string::npos && shade != std::string::npos &&
               sun < lamp && took < lean && lean < shade && t.find(lean_, lean + 1u) == std::string::npos;
    };
    bool ok = expect(in_order(text), "rt_transmit.hlsl: the lean comes after the cache's read, the sun's ray and the lamps', before the shading");
    // Planted: the lean before the cache's read, before the lamps' rays, and after the shading.
    const auto moved = [&](const std::string& before) {
        std::string t = text;
        t.erase(t.find(lean_), lean_.size());
        return t.insert(t.find(before), lean_);
    };
    ok &= expect(!in_order(moved("rt_sharc_find_drawn(last.l.h.at, last.l.h.ns")) && !in_order(moved("rt_grid_one(last.l.h.at, last.l.h.ns,")), "the lean before a ray is seen");
    std::string late = text;
    late.erase(late.find(lean_), lean_.size());
    ok &= expect(!in_order(late) && !in_order(late + lean_), "and left out, or after the shading");
    ok &= expect(!holds(body(text, "float3 bed_light("), ".ns = ") && !holds(text, "float3 bed_light(inout"), "rt_transmit.hlsl bed_light changes nothing of the hit");
    ok &= expect(!holds(text, "RT_REAR_NEAR") && !holds(shader("rt_shade.hlsli"), "RT_REAR_NEAR"), "a leaf seen through water or glass takes its far side's own light");
    return ok;
}

// Ground is left unlit under water (rt_surface.hlsl hidden_by_water) only where the water's picture covers the pixel whole: where
// rt_transmit.hlsl gives it a share of 1. The margin taken away, the planted fault, it goes dark along a shore's edge.
bool only_ground_water_hides_whole_is_left_unlit() {
    const std::string surface = shader("rt_surface.hlsl"), transmit = shader("rt_transmit.hlsl"), common = shader("rt_common.hlsli");
    bool ok = expect(holds(surface, "return -drawn.z - over.r > kHiddenSlacks * max(kClearSlack * -drawn.z, 1.0f) && under > kHiddenUnder;") &&
                         holds(surface, "over.a == 0.0f || class_ != kClassWater || dot(drawn, drawn) == 0.0f") &&
                         holds(surface, "(second || g_pass.y == 0u || !hidden_by_water(pixel))"),
                     "rt_surface.hlsl: the ground under water by the margin");
    ok &= expect(holds(transmit, "share = smoothstep(-kShoreEdge * slack, kShoreEdge * slack, drawn_z + s.at.z);"), "rt_transmit.hlsl: the water's share at a shore");
    const float slack_of = static_cast<float>(constant(common, "kClearSlack")), edge = static_cast<float>(constant(common, "kShoreEdge")),
                slacks = static_cast<float>(constant(surface, "kHiddenSlacks"));
    ok &= expect(slack_of > 0.0f && edge > 0.0f && slacks > 1.0f, "the three constants are read");
    const auto share = [&](float drawn_z, float water_z) {
        const float slack = std::max(slack_of * drawn_z, 1.0f), x = std::clamp((drawn_z - water_z + edge * slack) / (2.0f * edge * slack), 0.0f, 1.0f);
        return x * x * (3.0f - 2.0f * x);
    };
    bool planted = false;
    for (float z = 2.0f; z < 1.0e6f; z *= 1.7f) {
        const float slack = std::max(slack_of * z, 1.0f);
        for (float gap = -2.0f; gap < 8.0f; gap += 0.05f) {
            const float water_z = z - gap * slack;
            // The water's distance is a half float's: up to 1/2048 of it off.
            const bool hidden = z - water_z * (1.0f + 1.0f / 2048.0f) > slacks * slack || z - water_z * (1.0f - 1.0f / 2048.0f) > slacks * slack;
            ok &= expect(!hidden || share(z, water_z) >= 1.0f, "ground left unlit shows through no water");
            planted = planted || (z > water_z && share(z, water_z) < 0.999f);
        }
    }
    return ok && expect(planted, "with no margin, ground left unlit would show at the shore");
}

// The sun past the edge of the shade on a body light wanders in (rt_sun.hlsl, rt_reference.hlsl; rt_offset.hlsli rt_wander_lift): the ray
// goes by the body's round, outside it, and meets what stands between the body and the sun. A leg of ten flat sides, its normals the
// round shape's, at every place past the edge where its light shows (pbr_wrap_of): in the open all lit, and under an open shell (its
// inside toward the leg) all dark. Planted: a ray from inside the body that passes every inner wall answers lit under the shell, and
// one from the lit side's start, lifted by nothing, is stopped by the leg's own sides.
bool a_turned_faces_ray_goes_by_its_body() {
    const std::string sun = shader("rt_sun.hlsl"), paths = shader("rt_reference.hlsl"), offset = shader("rt_offset.hlsli");
    bool ok = expect(holds(sun, "(a.edge ? s.origin + rt_wander_lift(s.smooth_, a.way, -a.turned, a.wander)") && holds(sun, "g_ray_own_reach = kCharacterSkin;") &&
                         !holds(sun, "g_ray_own_reach = 200000.0f") && holds(paths, "rt_wander_lift(s.smooth_, rt_sun_about(s.smooth_), -turned, rt_record_wander(scatter))") &&
                         holds(paths, "if (facing > 0.0f || edge) {"),
                     "rt_sun.hlsl, rt_reference.hlsl: a place past the edge asks over its body's round, by a lit place's rule");
    ok &= expect(holds(offset, "const float3 out_ = n + way * past;") && holds(offset, "return out_ * (1.5f * wander * past / max(length(out_), 1e-4f));"),
                 "rt_offset.hlsli: the lift");
    enum class Start { Over, Inside, Unlifted };
    struct Seen {
        unsigned asked = 0u, dark = 0u;
    };
    const auto leg = [](Start start, bool shell, double round_at, double wander) {
        constexpr int kSides = 10;
        constexpr double kTurn = 2.0 * 3.14159265358979 / kSides;
        const double flat = round_at * std::cos(kTurn * 0.5), half = round_at * std::sin(kTurn * 0.5);
        Seen seen;
        for (int tilt = 0; tilt < 40; ++tilt) {
            const double sun_at = kTurn * tilt / 40.0, sx = std::cos(sun_at), sy = std::sin(sun_at);
            for (int side = 0; side < kSides; ++side) {
                const double mid = kTurn * (side + 0.5), nx = std::cos(mid), ny = std::sin(mid);
                for (int k = 1; k < 40; ++k) {
                    const double along = (k / 40.0 - 0.5) * 2.0 * half, px = nx * flat - ny * along, py = ny * flat + nx * along;
                    const double round = std::hypot(px, py), ux = px / round, uy = py / round, past = -(ux * sx + uy * sy);
                    if (past <= 0.0 || past >= std::min(0.35, 3.0 * wander / (wander + round_at))) {
                        continue;  // lit, or its light does not show
                    }
                    ++seen.asked;
                    double fx = px - nx * 0.008, fy = py - ny * 0.008;
                    if (start != Start::Inside) {
                        fx = px + ux * (round_at - round + 0.008);
                        fy = py + uy * (round_at - round + 0.008);
                    }
                    if (start == Start::Over) {
                        const double ox = ux + sx * past, oy = uy + sy * past, lift = 1.5 * wander * past / std::hypot(ox, oy);
                        fx += ox * lift;
                        fy += oy * lift;
                    }
                    bool stopped = shell && start != Start::Inside;  // the shell's inside, 40 units on: passed by the ray that passes them all
                    for (int wall = 0; wall < kSides && !stopped; ++wall) {
                        const double w = kTurn * (wall + 0.5), wx = std::cos(w), wy = std::sin(w), into = sx * wx + sy * wy;
                        if (into == 0.0) {
                            continue;
                        }
                        const double at = (flat - fx * wx - fy * wy) / into, hx = fx + sx * at, hy = fy + sy * at;
                        const bool behind = into > 0.0;
                        stopped = at > 0.0 && std::abs(hy * wx - hx * wy) <= half && !(behind ? start == Start::Inside || at < 12.0 : at < 3.0);
                    }
                    seen.dark += stopped ? 1u : 0u;
                }
            }
        }
        return seen;
    };
    for (const double round_at : {2.0, 8.5, 30.0, 120.0}) {
        for (const double wander : {0.2, 1.2, 4.0}) {
            const Seen open = leg(Start::Over, false, round_at, wander), under = leg(Start::Over, true, round_at, wander);
            ok &= expect(open.dark == 0u && under.dark == under.asked, "all of the edge is lit in the open and dark under the shell");
        }
    }
    const Seen inside = leg(Start::Inside, true, 8.5, 1.2), unlifted = leg(Start::Unlifted, false, 30.0, 4.0);
    ok &= expect(inside.asked > 100u && inside.dark == 0u, "a ray from inside, past every inner wall, is lit under the shell");
    return ok && expect(unlifted.asked > 100u && unlifted.dark * 20u > unlifted.asked, "a ray from the lit side's start is stopped by the body's own sides");
}

// Whole rows of the items, the matrices, the lamps and the lists are read wide (rt_common.hlsli RT_WIDE): a raw buffer's Load4 is four
// reads of a word each on Vulkan. Planted: one raw read of a whole row left in a pass. The rings' rows and the sea's words stand
// on no sixteen bytes and stay raw, and what the raster shares reads as it did.
bool whole_rows_are_read_wide() {
    const auto raw_reads = [](const std::string& text) {
        unsigned many = 0u;
        for (const char* buffer : {"g_items", "g_rows", "g_tiles", "g_drops"}) {
            const std::string call = std::string(buffer) + ".Load4(";
            for (std::size_t at = text.find(call); at != std::string::npos; at = text.find(call, at + 1u)) {
                many += text.compare(at + call.size(), 8u, "from_row") == 0 ? 0u : 1u;
            }
        }
        return many;
    };
    bool ok = true;
    for (const char* file : {"rt_common.hlsli", "rt_shade.hlsli", "rt_material.hlsli", "rt_mirror.hlsli", "rt_mirror_sprites.hlsli", "rt_water_vis.hlsli",
                             "rt_surface.hlsl", "rt_apply.hlsl", "rt_transmit.hlsl", "rt_clear.hlsl", "rt_volume.hlsl", "rt_sun.hlsl"}) {
        const std::string text = shader(file);
        ok &= expect(!text.empty() && raw_reads(text) == 0u, file);
    }
    const std::string common = shader("rt_wide.hlsli");
    ok &= expect(holds(common, "!defined(NEBULA_METAL) && !defined(NEBULA_PBR_ENHANCED_SURFACE_HLSLI)") &&
                     holds(common, "#define RT_WIDE(buffer, at) buffer##_wide[(at) >> 4u]") && holds(common, "#define RT_WIDE(buffer, at) buffer.Load4(at)"),
                 "rt_wide.hlsli: wide on Vulkan in the tracer's own passes, raw elsewhere");
    const std::string cache = shader("rt_sharc.hlsli");
    ok &= expect(holds(cache, "const uint2 held = RT_SHARC_KEY_AT(at);") && holds(cache, "const uint4 cell = RT_SHARC_CELL_AT(at);") && !holds(cache, "g_sharc_hash_read.") &&
                     !holds(cache, "g_sharc_data_read.") && holds(common, "#define RT_SHARC_KEY_AT(slot) g_sharc_hash_wide[slot]") &&
                     holds(common, "#define RT_SHARC_KEY_AT(slot) g_sharc_hash_read.Load2((slot) * 8u)") &&
                     holds(common, "#define RT_SHARC_CELL_AT(slot) g_sharc_data_read.Load4((slot) * 16u)"),
                 "rt_sharc.hlsli: the light cache's keys and cells the same");
    std::string planted = shader("rt_surface.hlsl");
    const std::size_t at = planted.find("RT_WIDE(g_rows, row)");
    ok &= expect(at != std::string::npos, "the planted fault has its place");
    if (at != std::string::npos) {
        planted.replace(at, 20u, "g_rows.Load4(row)");
        ok &= expect(raw_reads(planted) == 1u, "a raw read of a whole row is found");
    }
    return ok;
}

// A face turned from the sun is asked no ray and its V of 1 is no sample (kSunUnasked): no history, no tap. A strip of a turning body, a
// pixel of it a frame coming round from there into the shade where V is 0: none of that 1 stays. Counted as light, the planted fault,
// it left the shaded side of a walking Koopa's leg brown.
bool a_turned_faces_sun_is_no_sample() {
    const std::string sun = shader("rt_sun.hlsl"), time = shader("rt_sun_time.hlsl"), blur = shader("rt_sun_blur.hlsl"), tiles = shader("rt_sun_tiles.hlsl");
    bool ok = expect(holds(sun, "if (!layer_two) {\n                    v.w = kSunUnasked;") && holds(shader("rt_frame.hlsli"), "kSunUnasked = -1.0f;"), "rt_sun.hlsl: a turned face is told apart");
    ok &= expect(holds(tiles, "asked.a < 0.0f ? 0u") && holds(time, "near.a != 0.0f && asked.a >= 0.0f ? near.a : 0.0f") && holds(time, "raw.a < 0.0f ? 0.0f : 1.0f") &&
                         holds(time, "if (!(history.a > 0.0f)) {") && holds(time, "return was.a > 0.0f ?") && holds(blur, "if (theirs.a == 0.0f) {") &&
                         holds(blur, "centre.a == 0.0f"),
                 "the sun's filter takes it for no sample, over time and over space");
    const auto left_over = [](bool told_apart) {
        constexpr int kWide = 64;
        std::vector<float> v(kWide, 1.0f), age(kWide, told_apart ? 0.0f : 1.0f), v_next = v, age_next = age;
        float most = 0.0f;
        for (int frame = 1; frame < 40; ++frame) {
            for (int x = 0; x < kWide; ++x) {  // the pixels on the body: turned away past the edge, which comes one pixel nearer a frame
                const bool turned = x >= frame;
                if (turned) {
                    v_next[x] = 1.0f;
                    age_next[x] = told_apart ? 0.0f : 1.0f;
                    continue;
                }
                const bool known = age[x] > 0.0f;
                const float frames = known ? std::min(age[x] * 16.0f + 1.0f, 16.0f) : 1.0f;
                v_next[x] = known ? v[x] * (1.0f - 1.0f / frames) : 0.0f;  // its rays all meet its own body: 0
                age_next[x] = frames / 16.0f;
                most = std::max(most, v_next[x]);
            }
            v = v_next;
            age = age_next;
        }
        return most;
    };
    ok &= expect(left_over(true) == 0.0f, "none of a turned face's 1 is left in the shade it comes round to");
    return ok && expect(left_over(false) > 0.5f, "counted as light it would stay for frames");
}

// The sun pass takes its second ray, and its filter counts the rays, by one rule at one place of the history: counted as two where one
// was taken, the rays' mean passed for surer than it is and a still shadow's edge forgot.
bool the_suns_rays_are_counted_as_taken() {
    const std::string sun = shader("rt_sun.hlsl"), time = shader("rt_sun_time.hlsl");
    bool ok = expect(holds(sun, "rt_part_ultra(kPartSun) && second_ray_wanted(pixel, guide, int2(width, height))") &&
                         holds(sun, "return rt_toss_twice(was.a > 0.0f ? dot(was.rgb, (1.0f / 3.0f).xxx) : -1.0f);") &&
                         holds(time, "rt_part_ultra(kPartSun) && rt_toss_twice(was_there) ? 2.0f : 1.0f"),
                     "the second ray is asked and counted by the same rule");
    ok &= expect(holds(sun, "int2(floor(float2(px) + motion.xy + 0.5f))") && holds(time, "int2(floor(float2(at) + motion.xy + 0.5f))"), "and at the same place of the history");
    return ok && expect(holds(sun, "if (g_pass.w == 0u || (g_more.z & 2048u) != 0u || !rt_history()) {"), "without a history of its own it takes both");
}

// The sun's rays in a group's list (rt_sun.hlsl main): each pixel's one or two, every one traced once, the two of a pixel
// side by side so its first finds its second; the waves but the last whole. The planted fault: the threads take the list once and not
// again, and a group where every pixel takes two loses half of them.
bool a_groups_rays_are_each_traced_once() {
    const std::string sun = shader("rt_sun.hlsl");
    bool ok = expect(holds(sun, "for (uint e = flat; e < rays; e += kGroupThreads) {") && holds(sun, "for (uint w = flat; w < rays; w += kGroupThreads) {") &&
                     holds(sun, "s_rays[at + 1u] = place | kRaySecond;") && holds(sun, "sun_unpacked(s_seen[w + 1u])") && constant(sun, "kGroupSide") == 16.0 &&
                     holds(sun, "s_rays[2u * kGroupThreads];"),
                 "rt_sun.hlsl: the group's list is traced whole, a pixel's two rays side by side");
    const unsigned threads = static_cast<unsigned>(constant(sun, "kGroupSide") * constant(sun, "kGroupSide"));
    ok &= expect(threads == 256u, "a group of 16 x 16");
    const auto lost = [&](unsigned every, bool again) {
        std::vector<unsigned> list, traced;
        for (unsigned px = 0u; px < threads; ++px) {
            list.push_back(px);
            if (px % every == 0u) {
                list.push_back(px | 1u << 10u);
            }
        }
        traced.assign(list.size(), 0u);
        for (unsigned thread = 0u; thread < threads; ++thread) {
            for (std::size_t e = thread; e < list.size(); e += threads) {
                ++traced[e];
                if (!again) {
                    break;
                }
            }
        }
        bool paired = true;
        for (std::size_t e = 0u; e < list.size(); ++e) {
            paired = paired && ((list[e] >> 10u) == 0u || (e > 0u && list[e - 1u] == (list[e] & 1023u)));
        }
        return paired ? std::count(traced.begin(), traced.end(), 0u) + std::count_if(traced.begin(), traced.end(), [](unsigned n) { return n > 1u; }) : -1;
    };
    ok &= expect(lost(1u, true) == 0 && lost(7u, true) == 0 && lost(1000u, true) == 0, "every ray once, however many pixels take two");
    return ok && expect(lost(1u, false) == 256, "taken once by each thread, half the rays would be lost");
}

// One cell of the light cache drawn at its weight (rt_sharc.hlsli rt_sharc_find_drawn) gives over its draws the light the eight
// cells a level give together (rt_sharc_find_smooth), where some are not held too. The planted fault: a missing cell's share given
// to the fallback at once.
bool a_drawn_cell_is_the_smooth_light() {
    const std::string cache = shader("rt_sharc.hlsli");
    bool ok = expect(holds(cache, "const int3 cell = int3(floor(w / rt_sharc_size(at_level) - 0.5f + u));") && holds(cache, "const float3 low = floor(g - 0.5f);") &&
                         holds(cache, "const float3 f = g - 0.5f - low;") && holds(cache, "kSharcFallbackLevels = 2u;"),
                     "rt_sharc.hlsli: the drawn cell and the eight");
    std::uint32_t state = 77u;
    const auto random = [&] {
        state = state * 747796405u + 2891336453u;
        return static_cast<double>(((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u >> 8u) / 16777216.0;
    };
    const auto value = [](int x, int y, int z, int level, bool& held) {
        std::uint32_t h = static_cast<std::uint32_t>(x * 73856093 ^ y * 19349663 ^ z * 83492791 ^ level * 2654435);
        h ^= h >> 15u;
        h *= 0x85EBCA6Bu;
        h ^= h >> 13u;
        held = (h & 3u) != 0u;  // three cells of four
        return static_cast<double>(h >> 8u & 1023u) / 1023.0;
    };
    bool planted = false;
    for (int point = 0; point < 12; ++point) {
        const double w[3] = {random() * 40.0 - 20.0, random() * 40.0 - 20.0, random() * 40.0 - 20.0};
        double smooth = 0.0, left = 1.0;
        for (int level = 0; level < 3; ++level) {
            double light = 0.0, weight = 0.0;
            for (int k = 0; k < 8; ++k) {
                double wk = 1.0;
                int cell[3];
                for (int a = 0; a < 3; ++a) {
                    const double g = w[a] / (1 << level) - 0.5, low = std::floor(g), f = g - low;
                    cell[a] = static_cast<int>(low) + (k >> a & 1);
                    wk *= (k >> a & 1) != 0 ? f : 1.0 - f;
                }
                bool held = false;
                const double v = value(cell[0], cell[1], cell[2], level, held);
                light += held ? v * wk : 0.0;
                weight += held ? wk : 0.0;
            }
            smooth += left * light;
            left *= 1.0 - weight;
        }
        smooth += left * 5.0;  // the fallback, far from any cell's light
        double drawn = 0.0, early = 0.0;
        constexpr int kDraws = 1 << 18;
        for (int n = 0; n < kDraws; ++n) {
            double light = 5.0;
            for (int level = 0; level < 3; ++level) {
                int cell[3];
                for (int a = 0; a < 3; ++a) {
                    cell[a] = static_cast<int>(std::floor(w[a] / (1 << level) - 0.5 + random()));
                }
                bool held = false;
                const double v = value(cell[0], cell[1], cell[2], level, held);
                early += level == 0 ? (held ? v : 5.0) : 0.0;
                if (held) {
                    light = v;
                    break;
                }
            }
            drawn += light;
        }
        ok &= expect(std::abs(drawn / kDraws - smooth) < 0.015, "the drawn cells' mean is the smooth light");
        planted = planted || std::abs(early / kDraws - smooth) > 0.1;
    }
    return ok && expect(planted, "a missing cell's share given to the fallback at once would be another light");
}

// The eye's ray for the water's rings (rt_water_vis.hlsli water_vis_reach) ends past all water the clear layer may show
// (rt_transmit.hlsl: drawn_z + slack * 1.001) and no farther than that needs; over nothing drawn it has the whole reach.
// Ended at the drawn surface itself, the planted fault, it loses the sheet that runs on under a shore's sand.
bool the_waters_ray_ends_past_what_is_shown() {
    const std::string water = shader("rt_water_vis.hlsli"), vis = shader("rt_primary_vis.hlsl"), transmit = shader("rt_transmit.hlsl");
    bool ok = expect(holds(water, "return drawn_z > 0.0f ? min(drawn_z + 2.0f * max(kClearSlack * drawn_z, 1.0f), kWaterVisReach) : kWaterVisReach;") &&
                         holds(water, "ray.TMax = reach;") && holds(vis, "water_vis_reach(-place_at(int2(id.xy)).z)"),
                     "rt_water_vis.hlsli: the ray ends by the drawn depth");
    ok &= expect(holds(transmit, "const float slack = max(kClearSlack * drawn_z, 1.0f);") && holds(transmit, "-s.at.z > drawn_z + slack * 1.001f"),
                 "rt_transmit.hlsl: the last distance water is shown at is the one the ray's end is set by");
    const double slack = constant(shader("rt_common.hlsli"), "kClearSlack");
    ok &= expect(slack > 0.0, "kClearSlack is read");
    bool planted = false;
    for (float z = 1.0f; z < 3.9e6f; z *= 1.37f) {
        const float gap = std::max(static_cast<float>(slack) * z, 1.0f), shown = z + gap * 1.001f, reach = std::min(z + 2.0f * gap, 4000000.0f);
        ok &= expect(reach > shown || reach == 4000000.0f, "no water the clear layer shows is past the ray's end");
        ok &= expect(reach <= z * 1.011f + 2.0f, "and the ray goes no farther than a hundredth past the drawn surface");
        planted = planted || z < shown;
    }
    return ok && expect(planted, "ended at the drawn surface, it would lose the sheet at a shore's edge");
}

// One draw of a rough mirror's way (rt_sampling.hlsli rt_ggx_way; rt_reference_tests.cpp holds it to the lobe's integral): the
// reflections and every path of the reference take it, so neither can drift from the closure, or from the other.
bool a_lobes_way_is_drawn_once_for_all() {
    bool ok = true;
    for (const char* const name : {"rt_reflect.hlsl", "rt_reference.hlsl", "rt_reference_paths.hlsli"}) {
        const std::string text = shader(name);
        ok &= expect(holds(text, "rt_ggx_way") && !holds(text, "rt_ggx_reflect("), (std::string(name) + ": the lobe's way is rt_ggx_way's").c_str());
    }
    return ok;
}

// Ultra's two sun rays (rt_sun.hlsl): their V's mean and the nearer of the two distances, a blended thing's as a solid's, the
// same whichever of the two was drawn first; a miss (kNoOccluder, past every distance) never hides the other's.
bool two_sun_rays_are_one_whichever_is_first() {
    const std::string text = shader("rt_sun.hlsl");
    bool ok = expect(holds(text, "float4 v = float4(1.0f, 1.0f, 1.0f, kNoOccluder);\n    const float3 toward") &&
                         holds(text, "v = float4(0.0f, 0.0f, 0.0f, min(occluder + clear, kFarthestOccluder));") &&
                         holds(text, "v = float4(tint, min(first + clear, kFarthestOccluder));") &&
                         holds(text, "v = float4(0.5f * (v.rgb + other.rgb), min(v.w, other.w));"),
                     "rt_sun.hlsl: the two rays' distances are joined by the nearer, each from what its own ray met");
    const double none = constant(shader("rt_frame.hlsli"), "kNoOccluder"), far_ = constant(text, "kFarthestOccluder");
    ok &= expect(far_ > 0.0 && none > far_, "no caster is past every caster's distance");
    const auto way = [&](double first) { return first >= 0.0 ? std::min(first, far_) : none; };
    for (const double a : {-1.0, 0.0, 12.0, 900.0, 1.0e6}) {
        for (const double b : {-1.0, 3.0, 900.0, 1.0e6}) {
            const double one = std::min(way(a), way(b)), other = std::min(way(b), way(a));
            ok &= expect(one == other && (one == none) == (a < 0.0 && b < 0.0), "the rays swapped give the same distance");
        }
    }
    return ok;
}

// A soap bubble's two films (rt_clear.hlsl): what both send back and what both pass, a colour at a time, sum to 1 whatever
// the film's colour; and the far film's share is taken in one place (rt_transmit.hlsl leaves it out of the view through).
bool a_soap_bubble_sends_back_no_more_than_it_meets() {
    const std::string clear = shader("rt_clear.hlsl"), transmit = shader("rt_transmit.hlsl");
    bool ok = expect(holds(clear, "film ? 2.0f * film_r / (1.0f + film_r) : ") && !holds(clear, "film_back") &&
                         holds(transmit, "* (film ? 1.0f : (1.0f - far_f) / (1.0f + far_f));"),
                     "the two films' shares are one slab's, in rt_clear.hlsl alone");
    ok &= expect(holds(body(clear, "uint clear_mode("), "(g_items.Load(at + 60u) & 255u) == 0u ? kOpticFilm") &&
                     holds(transmit, "ior < kRtAirMost ? (g_items.Load(at + 60u) & 255u) == 0u : abs(ior - kRtWaterIor) < 0.015f && thickness < kThinGlass"),
                 "the two passes tell a film alike");
    for (int i = 0; i <= 100; ++i) {
        const double face = i / 100.0;
        for (const double swing : {0.0, 1.0, 2.0, 4.0}) {
            const double r = face * swing / std::max((1.0 - face) * (1.0 - face) + face * swing, 1.0e-6);
            // Every bounce between the two films summed.
            double back = r, passed = 0.0, between = 1.0 - r;
            for (int k = 0; k < 100000 && between > 1.0e-12; ++k) {
                passed += between * (1.0 - r);
                between *= r;
                back += between * (1.0 - r);
                between *= r;
            }
            const double share = 2.0 * r / (1.0 + r);
            ok &= expect(share <= 1.0 && (r > 0.999 || (std::abs(share - back) < 1.0e-6 && std::abs(1.0 - share - passed) < 1.0e-6)),
                         "a bubble's share is its two films' bounces summed");
        }
    }
    return ok;
}

// The sun's highlight lies in the same shadow of the surface's own relief as its body (rt_surface.hlsl's material alpha): one
// factor on the sun's V in each of the two passes, none on the sky's mirror.
bool a_reliefs_shadow_is_on_its_highlight() {
    const std::string mirror = shader("rt_reflect_out.hlsl");
    return expect(holds(shader("rt_surface.hlsl"), "float((class_ & 15u) | flags) / 255.0f, 1.0f - relief_shade);") &&
                      holds(shader("rt_apply.hlsl"), "reached * (1.0f - g_material.Load(pixel).a)") &&
                      holds(mirror, ": rt_untraced_v(i)) * (1.0f - material.a);") && mirror.find("material.a)") == mirror.rfind("material.a)") &&
                      holds(mirror, "const float3 spec = mirrors * (r.a > 0.0f ? r.rgb : i) + highlights(here);"),
                  "rt_reflect_out.hlsl: the relief's own shadow is on the sun's highlight once, and on no mirrored sky");
}

// A pool's pixel with white water over a share `p` of it (rt_clear.hlsl): p of the froth and 1 - p of the liquid, whose mirror
// F takes from the liquid alone. Under even light every split of it sums to 1 with a white froth; a fall keeps its own rule.
bool a_pools_froth_is_beside_its_mirror() {
    const std::string text = shader("rt_clear.hlsl");
    bool ok = expect(holds(text, "const float3 froth = kPlungeAlbedo * (sun * v + sky) * plunge;") &&
                         holds(text, "foam ? float3(1.0f, 1.0f, 1.0f) : 1.0f - plunge - mirror_rgb;") &&
                         holds(text, "const float3 below = keep_rgb * under + froth;") && !holds(text, "under = lerp(under, kPlungeAlbedo"),
                     "rt_clear.hlsl: white water's light is laid whole on its own share of the pixel");
    for (const double p : {0.0, 0.1, 0.5, 0.9, 1.0}) {
        for (const double f : {0.0, 0.02, 0.5, 1.0}) {
            const double mirror = f * (1.0 - p), liquid = 1.0 - p - mirror;
            ok &= expect(liquid >= -1.0e-12 && std::abs(p + mirror + liquid - 1.0) < 1.0e-12 && std::abs(liquid - (1.0 - p) * (1.0 - f)) < 1.0e-12,
                         "froth, mirror and liquid share the pixel");
        }
    }
    return ok;
}

// The composite (rt_apply.hlsl) comes after every filter: what it draws by chance is seen as it fell. Its one random pick is
// a black hole's lens; a thin sheet's far side is the radiance cache's, read between its cells.
bool the_composite_draws_no_light_by_chance() {
    const std::string apply = shader("rt_apply.hlsl");
    std::size_t seeds = 0u;
    for (std::size_t at = apply.find("rt_seed("); at != std::string::npos; at = apply.find("rt_seed(", at + 1u)) {
        ++seeds;
    }
    return expect(holds(apply, "rt_sharc_find_smooth(place_at(pixel.xy), -smooth_, light)") && apply.find("rt_rear_light(") == std::string::npos && seeds == 1u &&
                      holds(body(apply, "bool rt_lens("), "rt_seed("),
                  "rt_apply.hlsl: a thin sheet's far side is read smoothly, and nothing but a lens is drawn by chance");
}

// A shadow goes with its caster (rt_sun_time.hlsl): a pixel's own ray never widens what its history is held in (one toss let a
// walking Koopa's old shadow through in specks), a history that the 25 rays about it leave behind is let go, and the blur
// after reaches a neighbour at every contact: under a pixel wide, its second run read the pixel itself eight times.
bool a_shadow_goes_with_its_caster() {
    const std::string time = shader("rt_sun_time.hlsl"), blur = shader("rt_sun_blur.hlsl"), tiles = shader("rt_sun_tiles.hlsl");
    const std::string filter = body(time, "void main(uint3 id");
    bool ok = expect(!filter.empty() && !holds(filter, "min(raw") && !holds(filter, "max(raw"), "rt_sun_time.hlsl: one ray never widens the hold");
    ok &= expect(holds(filter, "rt_toss_error(") && holds(filter, "rt_toss_moved(was_sum / both, now_sum / both,") && holds(filter, "run = rt_dark_run(run < 1.0e8f ? run : 0.0f, rays_about, lit_about <= 0.0f);") && holds(filter, "rt_age_with(count / most_frames(), run)") && holds(filter, "frames += rt_age_of(history.a) * w;") && holds(shader("rt_sun_blur.hlsl"), "rt_age_of(centre.a) * 16.0f") && holds(filter, "rt_moved_frames(most_frames(), max(moved, stirred),") && holds(filter, "stirred = rt_moves_itself(moved_itself(pixel, guide.r, motion.xy));"),
                 "rt_sun_time.hlsl: a history left behind is held nearer and made young");
    ok &= expect(holds(blur, "radius = max(radius * 0.5f, 1.0f);") && holds(blur, "all(at == pixel)"), "rt_sun_blur.hlsl: no run reads only the pixel itself");
    ok &= expect(holds(tiles, "g_jumps >= kGrainy ? 1.0f"), "rt_sun_tiles.hlsl: a tint that jumps from pixel to pixel is filtered");
    return ok;
}

// One rule for every signal's history (rt_history.hlsli): no pixel's own ray widens what its history is held in, the share a
// change takes is graded (rt_short's `moved`, rt_moved_frames), a spike meets one limit, and a history older than a quarter of a
// second counts for little until it is seen again (rt_revalidated, the walk's kRtLongGap).
bool every_history_forgets_by_one_rule() {
    bool ok = true;
    for (const char* file : {"rt_lights_time.hlsl", "rt_near_time.hlsl", "rt_reflect_time.hlsl", "rt_clear_time.hlsl", "rt_sun_time.hlsl", "rt_history.hlsli"}) {
        const std::string text = shader(file);
        ok &= expect(!text.empty() && !holds(text, "min(raw.") && !holds(text, "min(raw, ") && !holds(text, "min(least, raw") && !holds(text, "max(most, raw") && !holds(text, "max(high, own"),
                     (std::string(file) + ": no ray widens its own hold").c_str());
        if (std::string_view(file) != "rt_history.hlsli") {
            ok &= expect(holds(text, "rt_revalidated("), (std::string(file) + ": a history over a quarter of a second old is young").c_str());
        }
        if (std::string_view(file) != "rt_sun_time.hlsl") {  // (a coin toss has no spike)
            ok &= expect(holds(text, "rt_outlier("), (std::string(file) + ": the one limit of a spike").c_str());
        }
    }
    const std::string frame = shader("rt_frame.hlsli");
    std::ifstream walk_in(g_root + "/runtime/src/render/core/rt_walk.h", std::ios::binary);
    std::stringstream walk;
    walk << walk_in.rdbuf();
    return ok & expect(holds(frame, "static const uint kLongGap = 1u << 25u;") && holds(walk.str(), "kRtLongGap = 1u << 25u;"), "the long gap's bit on both sides");
}

// What the clear layer averages is light (rt_clear.hlsl, rt_clear_time.hlsl): the tone and the fog are laid on the average, once.
bool the_clear_layer_averages_light() {
    const std::string clear = shader("rt_clear.hlsl"), time = shader("rt_clear_time.hlsl"), filter = body(time, "void main(uint3 id"), put = body(time, "void put(");
    return expect(holds(clear, "as_light ? max(colour, 0.0f) : rt_tone(colour)") && !filter.empty() && !holds(filter, "rt_tone(") && !holds(filter, "rt_fogged(") &&
                      holds(put, "rt_tone(light)") && holds(put, "rt_fogged("),
                  "rt_clear_time.hlsl: light in the history, the tone and the fog on its average");
}

// A ray where its own surface has too few taps to judge it (a finger, a bevel one to three pixels wide, a tight curve) is bounded
// by every surface's rays about it, in each filter over time that bounds a spike: the lamps' light and highlights, the mirrors'
// firefly guard, and the near light. The near light's had no bound there (the planted fault: its else taken away), and a
// bounce off Mario's red shirt or blue overalls stood on his glove as a speck in the Observatory's dark (the owner, 12-21).
// A bound only: no light of another surface is taken into the pixel's own, and the same-surface test is untouched.
bool a_few_taps_ray_is_bounded_by_all_about_it() {
    const std::string near_time = body(shader("rt_near_time.hlsl"), "void main(uint3 id"), lights = body(shader("rt_lights_time.hlsl"), "void main(uint3 id");
    bool ok = expect(holds(near_time, "} else {\n            raw_light *= min(1.0f, rt_outlier(rt_ray_light(any_first, any_square, was)) / max(rt_luminance(raw_light), 1e-6f));") &&
                         holds(near_time, "any_first += any_lum;") && holds(near_time, "if (s_slot[e] != slot || !rt_tile_faces(s_facing[e], facing, normal)) {"),
                     "rt_near_time.hlsl: a ray with under three taps of its surface is bounded by every surface's about it");
    ok &= expect(holds(lights, "raw *= min(1.0f, rt_outlier(rt_ray_light(any_first, any_square, was)) / max(dot(raw, kLuminance), 1e-6f));") &&
                     holds(lights, "rt_outlier(rt_ray_light(spec_any_first, spec_any_square, spec_was))"),
                 "rt_lights_time.hlsl: the lamps' light and highlights the same");
    // Their light is never taken in: any_first feeds no sum of the pixel's own.
    for (const char* sum : {" first += any", " light_first += any", " lum_first += any", " spec_first += any"}) {
        ok &= expect(!holds(near_time, sum) && !holds(lights, sum), "no light of another surface is taken into the pixel's own");
    }
    // The near light over five by five by how nearly each tap faces the same way, the far field's eighth power: a curved finger's
    // neighbours 20 degrees off count 0.53 each, a wall's corner 0. Held to 16 degrees (the planted fault), the finger had its own.
    const std::string up = body(shader("rt_indirect_up.hlsl"), "float4 near_seen(");
    const auto eighth = [](double degrees) { return std::pow(std::cos(degrees * 3.14159265358979 / 180.0), 8.0); };
    ok &= expect(eighth(20.0) > 0.5 && eighth(90.0) < 1e-6 && eighth(45.0) < 0.07, "a curve's neighbours count, a corner's not");
    ok &= expect(holds(up, "const float w = kBinomial[abs(x)] * kBinomial[abs(y)] * facing;") && holds(up, "facing *= facing;") &&
                     !holds(up, ">= kRtSameFacing"),
                 "rt_indirect_up.hlsl: the near light by how nearly each tap faces the same way");
    return ok;
}

// Where a reflection's two histories are both read (the surface's place and its mirror image's: rt_reflect_time.hlsl), the
// one nearer this frame's light about the pixel is right for a clear mirror, whose rays agree. Where a few bright rays carry
// the light (one in twenty meeting a lamp), the read holding no bright ray stood nearer that mean nearly every frame, and the
// read holding one was let go: the gold ring pad in the Observatory lost 22 % of its light while the eye moved (gold6 12-21).
// Taken evenly there (rt_even_reads), each read is the light's mean and so is their average. Simulated: a row of pixels, two
// reads 3 pixels apart from one history of 16 frames, rays of 20 with a chance of 1 in 20, this frame's 25 about each pixel.
// The planted fault, the nearer alone, keeps under 90 % of the light; the even reads keep it within 2 %. A held length (the
// history's nearness) places the image read: by this frame's ray it was looked for in a new place each frame.
bool a_reflections_two_reads_keep_their_light() {
    const std::string text = shader("rt_reflect_time.hlsl"), time = body(text, "void main(uint3 id");
    const auto even_reads = [](double mean, double spread) { return std::clamp(2.0 * spread / std::max(mean, 1.0e-4) - 1.0, 0.0, 1.0); };
    const auto kept_light = [&](bool even) {
        const int width = 256, frames = 16, apart = 3;
        const double bright = 20.0, chance = 0.05, mean = bright * chance, spread = bright * std::sqrt(chance * (1.0 - chance));
        std::vector<double> history(width, mean), next(width), rays(width);
        std::uint32_t seed = 5u;
        double sum = 0.0;
        int counted = 0;
        for (int frame = 0; frame < 3000; ++frame) {
            for (double& ray : rays) {
                seed = seed * 1664525u + 1013904223u;
                ray = static_cast<double>(seed >> 8u) / 16777216.0 < chance ? bright : 0.0;
            }
            for (int x = 0; x < width; ++x) {
                double about = 0.0;
                for (int k = -12; k <= 12; ++k) {
                    about += rays[static_cast<std::size_t>((x + k + width) % width)];
                }
                about /= 25.0;
                const double surface = history[static_cast<std::size_t>(x)], image = history[static_cast<std::size_t>((x + apart) % width)];
                const double nearer = std::abs(surface - about) < std::abs(image - about) ? 0.0 : 1.0;
                const double to_image = even ? nearer + (0.5 - nearer) * even_reads(mean, spread) : nearer;
                const double held = surface + (image - surface) * to_image;
                next[static_cast<std::size_t>(x)] = held + (rays[static_cast<std::size_t>(x)] - held) / frames;
            }
            history.swap(next);
            if (frame >= 1000) {
                for (const double h : history) {
                    sum += h;
                }
                counted += width;
            }
        }
        return sum / counted / mean;
    };
    const double evenly = kept_light(true), planted = kept_light(false);
    std::cout << "two reads: the even reads keep " << evenly << " of the light, the nearer alone (planted) " << planted << "\n";
    bool ok = expect(std::abs(evenly - 1.0) < 0.02 && planted < 0.9, "where a few bright rays carry the light, the two reads are taken evenly");
    ok &= expect(even_reads(1.0, 0.1) == 0.0 && even_reads(1.0, 0.5) == 0.0 && even_reads(1.0, 1.0) == 1.0 && even_reads(1.0, 4.4) == 1.0,
                 "a clear mirror's agreeing rays keep the nearer read");
    ok &= expect(holds(text, "return saturate(2.0f * spread / max(mean, 1.0e-4f) - 1.0f);") &&
                     holds(time, "to_image = one_image ? 0.0f : lerp(nearer, 0.5f, rt_even_reads(surface_kept.y, surface_kept.z));") &&
                     holds(time, "history = lerp(by_surface, by_image, to_image);") && holds(time, "kept = lerp(surface_kept, image_kept, to_image);") &&
                     !holds(time, "history = take_surface ? by_surface : by_image;"),
                 "rt_reflect_time.hlsl: the two reads, the nearer or evenly by the rays' spread");
    return ok & expect(holds(time, "const float held_away = surface_weight > 0.01f && surface_near > 0.0f ? 1.0f / surface_near : ray_length;") &&
                           holds(time, "met = min(held_away, 1000000.0f);") && !holds(time, "met = min(ray_length, 1000000.0f);"),
                       "rt_reflect_time.hlsl: the image is looked for by the held length");
}

// A rough body under a sharp coat is smoothed by its body (rt_reflect_space.hlsl, rt_lobe.hlsli), and a moving or bulging mirror's
// image is looked for where it stood (rt_reflect_time.hlsl; the optics: rt_reuse_tests.cpp).
bool a_reflections_history_goes_with_its_surface() {
    const std::string space = shader("rt_reflect_space.hlsl"), time = body(shader("rt_reflect_time.hlsl"), "void main(uint3 id");
    // A coated body's frames are counted by its coat's lobe (rt_reflect_time.hlsl) and its blur widened by those same frames: by the body's
    // own, the planted fault, a lacquer's settled average of 8 frames passed for half of 32 and its blur stayed twice as wide.
    const auto frames_of = [](double rough) { return 8.0 + 24.0 * std::clamp((rough - 0.05) / 0.25, 0.0, 1.0); };
    const double body_rough = 0.5, coat = 0.05, held = frames_of(coat);
    bool ok = expect(std::sqrt(frames_of(coat) / held) == 1.0 && std::sqrt(frames_of(body_rough) / held) > 1.9, "a settled coat widens nothing; by its body it would twofold");
    ok &= expect(holds(space, "saturate((behind.a - 0.05f) / 0.25f)") && holds(time, "about.spread, roughness)") && !holds(body(space, "void main(uint3 id"), "g_item_map"),
                 "rt_reflect_space.hlsl: the frames by the lobe they were counted by, kept with them");
    ok &= expect(holds(shader("rt_spec_space.hlsl"), "own = rt_lobe_blurred(") && !holds(body(shader("rt_spec_space.hlsl"), "void main(uint3 id"), "rt_lobe_rough("),
                 "rt_spec_space.hlsl: a lacquer's body is smoothed as a rough face");
    // A silhouette before the mirrored sky: the first step's mean of one miss and eight hits ten units off is no miss's length (the planted
    // fault reads it so), and the sign, which a half float keeps, still says what the pixel's own ray met.
    const double none = constant(shader("rt_frame.hlsli"), "kNoOccluder"), mean_length = (none + 8.0 * 10.0) / 9.0;
    const auto is_miss = [&](double handed) { return handed < 0.0 || handed >= none; };
    ok &= expect(none > 60000.0 && mean_length < none && !is_miss(mean_length) && is_miss(-mean_length) && is_miss(none) && !is_miss((8.0 * 10.0 + none) / 9.0),
                 "a miss beside near hits is told by its sign, not its length");
    ok &= expect(holds(space, "const bool missed = centre.a < 0.0f || centre.a >= kNoOccluder;") && holds(space, "const float handed = step_ == 1 && missed ? -reach : reach;") &&
                     holds(space, "near.a != 0.0f ? abs(value.a) : 0.0f") && holds(space, "step_ == 1 ? centre.a : own_length") && !holds(space, "widen, centre.a >= kNoOccluder"),
                 "rt_reflect_space.hlsl: the first step hands on that a ray met nothing, the last hands on a length");
    // The length the steps over space go by is held over the frames as the light is. High casts one ray of a 2 x 2 block a frame, turning
    // over four frames; by this frame's ray alone (the planted fault) a pipe's pixel whose block's rays met things 10 and 40 units off
    // changed its footprint, its taps and their weights each frame, and the library's metal pipes stepped two frames bright, two dark.
    // Held as nearness over 32 frames the footprint, t / (d + t) at d = 20, moves under 3 % of what it swung (2.8 %).
    const auto footprint = [](double t) { return t / (20.0 + t); };
    const double seen[4] = {10.0, 10.0, 40.0, 40.0};
    double nearness = 1.0 / 25.0, held_low = 1.0e9, held_high = 0.0;
    for (int frame = 0; frame < 400; ++frame) {
        nearness += (1.0 / seen[frame % 4] - nearness) / 32.0;
        if (frame >= 396) {
            held_low = std::min(held_low, footprint(1.0 / nearness));
            held_high = std::max(held_high, footprint(1.0 / nearness));
        }
    }
    const double swing = footprint(40.0) - footprint(10.0);
    ok &= expect(swing > 0.3 && held_high - held_low < 0.03 * swing, "a held length steadies the footprint a turning ray swings");
    ok &= expect(holds(time, "near_now = traced ? lerp(held_near, 1.0f / max(ray_length, 1.0f), 1.0f / max(n, 1.0f)) : held_near;") &&
                     holds(time, "g_out[id.xy] = rt_finite(float4(now, held_length));") && !holds(time, "g_out[id.xy] = rt_finite(float4(now, ray_length));") &&
                     holds(shader("rt_reflect_time.hlsl"), "near += w / max(history.a, 1.0f);"),
                 "rt_reflect_time.hlsl: the length handed to the steps over space is held over the frames, as nearness");
    return ok & expect(holds(space, "rt_lobe_blurred_by(") && holds(space, "kFewTaps"), "rt_reflect_space.hlsl: the body's lobe sets the taps, and few are told") &
           expect(holds(time, "rt_footprint(") && holds(time, "rt_mirrored(") && holds(time, "bulge_at("), "rt_reflect_time.hlsl: a moving and a curved mirror");
}

// A filter's group keeps little (rt_tile.hlsli): a processor runs as many groups at a time as its shared memory holds, and 16 KB a group
// (the planted fault: the same tile unpacked) left room for two. Counted from the text: each groupshared array's elements by its words.
bool a_groups_memory_is_small() {
    const auto bytes_of = [](const std::string& text) {
        std::map<std::string, double> sides;
        for (const char* name : {"kGroupSide", "kTile", "kTileMost", "kWidestKept"}) {
            const std::string is = std::string(name) + " = ";
            const std::size_t at = text.find(is);
            if (at == std::string::npos) {
                continue;
            }
            const std::string value = text.substr(at + is.size(), text.find_first_of(";,", at) - at - is.size());
            const double group = sides.count("kGroupSide") != 0u ? sides["kGroupSide"] : 8.0;
            sides[name] = value == "kGroupSide + 4"   ? group + 4.0
                          : value == "kGroupSide + 2" ? group + 2.0
                          : value == "(kGroupSide + 8) * (kGroupSide + 8)" || value == "(kGroupSide + 4 * kWidestKept) * (kGroupSide + 4 * kWidestKept)"
                              ? (group + 8.0) * (group + 8.0)
                              : std::atof(value.c_str());
        }
        double bytes = 0.0;
        for (std::size_t at = text.find("\ngroupshared "); at != std::string::npos; at = text.find("\ngroupshared ", at + 1u)) {
            const std::string line = text.substr(at + 13u, text.find(';', at) - at - 13u);
            const std::string type = line.substr(0u, line.find(' '));
            const double words = type.back() >= '2' && type.back() <= '4' ? type.back() - '0' : 1.0;
            const double many = holds(line, "[kTile * kTile]") ? sides["kTile"] * sides["kTile"] : holds(line, "[kTileMost]") ? sides["kTileMost"] : 1.0;
            bytes += 4.0 * words * many * static_cast<double>(1 + std::count(line.begin(), line.end(), ','));  // each name of one declaration
        }
        return bytes;
    };
    bool ok = expect(bytes_of("x\ngroupshared uint a, b, c;\ngroupshared uint2 d;\n") == 20.0, "every name of a declaration is counted");
    ok &= expect(bytes_of(shader("rt_lights_time.hlsl")) == 6412.0, "rt_lights_time.hlsl: its tile and three words beside it");
    const struct {
        const char* file;
        double most;
    } filters[] = {{"rt_sun_time.hlsl", 7200.0}, {"rt_sun_blur.hlsl", 7200.0}, {"rt_near_time.hlsl", 7200.0}, {"rt_lights_time.hlsl", 7200.0}, {"rt_lights_variance.hlsl", 7200.0},
                   {"rt_lights_space.hlsl", 7200.0}, {"rt_spec_space.hlsl", 7200.0}, {"rt_indirect_up.hlsl", 7200.0}, {"rt_reflect_time.hlsl", 7200.0},
                   {"rt_reflect_space.hlsl", 9300.0}};
    for (const auto& filter : filters) {
        const double bytes = bytes_of(shader(filter.file));
        std::printf("  %s: %.0f bytes a group\n", filter.file, bytes);
        ok &= expect(bytes >= 4.0 && bytes <= filter.most, filter.file);
    }
    return ok && expect(bytes_of("\nstatic const int kGroupSide = 16, k = 1;\nstatic const int kTile = kGroupSide + 4;\ngroupshared float2 a[kTile * kTile];\ngroupshared float3 "
                                 "b[kTile * kTile];\ngroupshared float4 c[kTile * kTile];\ngroupshared float d[kTile * kTile];\n") == 16000.0,
                        "the unpacked tile is told");
}

// What a tile's word gives back (rt_tile.hlsli): a light's channels within half a step of its brightest's 511, a direction within a tenth of a
// degree, a roughness its very byte. The planted fault: the exponent left where rounding reaches the next power of two, half the light.
bool a_packed_tile_is_what_it_was() {
    const std::string tile = shader("rt_tile.hlsli");
    bool ok = expect(holds(tile, "int e = max(int(asuint(most) >> 23u) - 127, -16) + 16;") && holds(tile, "float scale = asfloat(uint(127 + 24 - e) << 23u);") &&
                         holds(tile, "if (uint(most * scale + 0.5f) > 511u) {") && holds(tile, "asfloat((127u + (packed >> 27u) - 24u) << 23u)") &&
                         holds(tile, "* 4094.0f + 0.5f") && holds(tile, "/ 4094.0f * 2.0f - 1.0f"),
                     "rt_tile.hlsli's forms");
    const auto worst = [](bool next_power) {
        double most_off = 0.0;
        std::uint32_t seed = 7u;
        for (int n = 0; n < 200000; ++n) {
            seed = seed * 1664525u + 1013904223u;
            float light[3];
            const float size = std::exp2(static_cast<float>(seed >> 8u & 1023u) / 1023.0f * 30.0f - 14.0f);
            for (int c = 0; c < 3; ++c) {
                seed = seed * 1664525u + 1013904223u;
                light[c] = std::min(size * static_cast<float>(seed >> 8u & 4095u) / 4095.0f, 65408.0f);
            }
            light[n % 3] = std::min(n % 5 == 0 ? std::nextafter(size, 0.0f) : size, 65408.0f);
            const float most = std::max({light[0], light[1], light[2]});
            int e = std::max(static_cast<int>(std::bit_cast<std::uint32_t>(most) >> 23u) - 127, -16) + 16;
            float scale = std::bit_cast<float>(static_cast<std::uint32_t>(127 + 24 - e) << 23u);
            if (next_power && static_cast<std::uint32_t>(most * scale + 0.5f) > 511u) {
                e += 1;
                scale *= 0.5f;
            }
            const float back = std::bit_cast<float>((127u + static_cast<std::uint32_t>(e) - 24u) << 23u);
            for (const float v : light) {
                most_off = std::max(most_off, std::abs(static_cast<double>(static_cast<float>(static_cast<std::uint32_t>(v * scale + 0.5f) & 511u) * back) - v) / most);
            }
        }
        return most_off;
    };
    ok &= expect(worst(true) <= 0.5 / 256.0 + 1e-6, "a light is within half a step");
    ok &= expect(worst(false) > 0.4, "the exponent left behind would lose the light");
    const double step = 2.0 / 4094.0;  // the octahedral square's; a step across it turns a direction by at most about twice as much
    return ok & expect(step * 2.0 * 180.0 / 3.14159265 < 0.1, "a direction is within a tenth of a degree");
}

// A hard shadow's edge on skin lets no light into the shade (rt_sun_time.hlsl, rt_sun_blur.hlsl): the curve of skin takes V to the power 2/3
// (pbr_scattered_shadow), so a hundredth of the sun shows as a twentieth. A pixel of V 0 with the lit side a pixel away, new on the
// picture and blurred twice; the planted faults, each as it was: three quarters of the mean, a disc that crosses the edge, and a
// disc widened by a sun that grazes a turned face.
bool a_hard_shadows_edge_stays_dark() {
    const std::string time = shader("rt_sun_time.hlsl"), blur = shader("rt_sun_blur.hlsl");
    bool ok = expect(holds(time, "const bool edge = max(spread.r, max(spread.g, spread.b)) > kEdgeSpread && all(raw.rgb < 0.05f);") && holds(time, "lerp(mean, raw.rgb, edge ? 1.0f : 0.25f)"),
                     "rt_sun_time.hlsl: a new pixel beside an edge keeps its own ray");
    // A shade a coloured pane tints is no full shade: by its red alone, the planted fault, cyan light passed for none and one ray was kept.
    const auto full_shade = [](double r, double g, double b) { return std::max(r, std::max(g, b)) < 0.05; };
    ok &= expect(full_shade(0.0, 0.0, 0.0) && full_shade(0.04, 0.04, 0.04) && !full_shade(0.0, 0.8, 0.8) && !full_shade(0.0, 0.0, 0.5) && !full_shade(0.6, 0.0, 0.0),
                 "dark in every colour is full shade, and no tint is");
    // A leaf or a cloud lit from behind keeps its penumbra; skin turned from the sun has none; under two suns every face is toward its own.
    ok &= expect(holds(blur, "float nl_sun = dot(n, rt_sun_about(n));") && holds(blur, "if (nl_sun < 0.0f && lit_through(pixel)) {") && holds(blur, "nl_sun = -nl_sun;") &&
                     holds(body(blur, "bool lit_through("), "& kTwoSided) != 0u") && holds(body(blur, "bool lit_through("), "kItemBytes + 56u) >> 26u != 0u") &&
                     constant(blur, "kTwoSided") == 128.0 && holds(shader("rt_common.hlsli"), "kSurfaceTwoSided = 128u") &&
                     holds(shader("rt_sun.hlsl"), "a.through = own_item != 0u ? float(g_items.Load(g_at.x + (own_item - 1u) * kItemBytes + 56u) >> 26u) / 63.0f : 0.0f;"),
                 "rt_sun_blur.hlsl: the sheets lit through are rt_sun.hlsl's");
    const auto wide = [](double nl, bool sheet) {
        nl = nl < 0.0 && sheet ? -nl : nl;
        return nl > 0.0 ? 1.0 / std::max(nl, 0.35) : 0.0;
    };
    ok &= expect(wide(-0.7, true) == wide(0.7, true) && wide(-0.2, false) == 0.0 && wide(0.7, false) > 0.0, "a sheet's penumbra from behind is its penumbra from before");
    ok &= expect(holds(blur, "hard = radius <= kHardRadius;") && holds(blur, "(hard ? saturate(1.0f - apart / step_limit) : 1.0f)") &&
                     holds(blur, "const float settled = saturate((rt_age_of(centre.a) * 16.0f * rt_history_scale() - 1.0f) / 4.0f);") &&
                     holds(blur, "const float step_limit = lerp(1.0f, kHardStep, settled);") &&
                     holds(blur, "nl_sun > 0.0f ? 2.0f * g_sun.w * g_distance.Load(int3(pixel, 0)) / max(nl_sun, 0.35f) : 0.0f") && holds(blur, "rt_unpack_normal(near.a)) < kRtSameFacing") &&
                     !holds(blur, "abs(dot(n, g_sun.xyz))") && holds(blur, "const float apart = max(off.r, max(off.g, off.b));"),
                 "rt_sun_blur.hlsl: a hard shadow's disc stops at its edge, and a turned face has none");
    const double hard_step = constant(blur, "kHardStep");
    const auto shown = [&](bool edge_kept, bool edge_stops) {
        double v[33] = {}, next[33] = {};
        for (int x = 0; x < 33; ++x) {  // the caster's side under 16, lit from there
            double mean = 0.0;
            for (int k = -2; k <= 2; ++k) {
                mean += std::clamp(x + k, 0, 32) >= 16 ? 0.2 : 0.0;
            }
            const double raw = x >= 16 ? 1.0 : 0.0, spread = std::sqrt(std::max(mean - mean * mean, 0.0));
            v[x] = edge_kept && spread > 0.25 && raw < 0.05 ? raw : 0.75 * mean + 0.25 * raw;
        }
        for (int run = 0; run < 2; ++run) {
            for (int x = 0; x < 33; ++x) {
                double sum = v[x], weight = 1.0;
                for (int k = -1; k <= 1; k += 2) {
                    const double there = v[std::clamp(x + k, 0, 32)];
                    const double w = 4.0 * std::exp(-1.2) * (edge_stops ? std::clamp(1.0 - std::abs(there - v[x]) / hard_step, 0.0, 1.0) : 1.0);
                    sum += there * w;
                    weight += w;
                }
                next[x] = sum / weight;
            }
            std::copy(std::begin(next), std::end(next), std::begin(v));
        }
        return *std::max_element(v, v + 16);
    };
    ok &= expect(shown(true, true) < 0.01, "no light is left in the shade beside a hard edge");
    return ok & expect(shown(false, true) > 0.1 && shown(true, false) > 0.1, "the mean, or the disc, across it would leave some");
}

// A metal in a metal shows what its own mirror ray met (rt_reflect.hlsl, rt_shade.hlsli rt_hit_lit kRtShadeMirrorGiven), once: the sky it
// would have seen without that ray is not laid over it, and a lamp that ray meets is seen there, for no other way brings it.
bool a_traced_mirror_takes_the_skys_place() {
    // What a hit of a mirror ray is asked for: the metal itself its lamps' rays and that its mirror is given, what its mirror met the lamps it
    // shows, both the sun's ray. Planted: each of the two words left out.
    const auto metals_flags = [](const std::string& text) {
        const std::string call = text.substr(std::min(text.find("rt_hit_radiance_with(bounce,"), text.size()), 400u), ask = call.substr(0u, call.find("metal_hit ? o : bounce_o"));
        return holds(ask, "metal_hit ? kRtShadeSunRay | kRtShadeLightRay | given : kRtShadeSunRay | kRtShadeLighting | kRtShadeLampsShown");
    };
    const auto without = [](std::string text, const std::string& word) {
        const std::size_t at = text.find(word, text.find("rt_hit_radiance_with(bounce,"));
        return at == std::string::npos ? text : text.erase(at, word.size());
    };
    const std::string shade = shader("rt_shade.hlsli"), mirror = shader("rt_reflect.hlsl"), lit = body(shade, "float3 rt_hit_lit(");
    const std::string bounce = body(mirror, "void main(uint3 id");
    return expect(holds(lit, "const float3 seen = given ? o : d + (lighting ? o : rt_environment_sky(") && holds(lit, "given = (options & kRtShadeMirrorGiven) != 0u;"),
                  "rt_shade.hlsli: the light a mirror's ray brought is what the mirror shows") &
           expect(holds(mirror, "given = kRtShadeMirrorGiven;") && metals_flags(mirror) && !metals_flags(without(mirror, "kRtShadeLightRay | given")) && !metals_flags(without(mirror, " | kRtShadeLampsShown")),
                  "rt_reflect.hlsl: a metal whose mirror way was traced says so, and the lamps on it are seen") &
           expect(constant(shade, "kRtShadeMirrorGiven") == 64.0 && constant(shade, "kRtShadeLampsShown") == 128.0 && !bounce.empty(), "each option its own bit");
}

// A thing that bends keeps its history (rt_same_surface.hlsli rt_footprint): a limb that turns by 30 degrees a frame, its normal then found
// among the four pixels about where it was. Asked to face as the eye's turn alone would have it, the planted fault, no tap is its own.
bool a_bending_surface_keeps_its_history() {
    const std::string same = shader("rt_same_surface.hlsli");
    bool ok = expect(holds(same, "float best = kRtTurnMost;") && constant(same, "kRtTurnMost") == 0.8, "rt_same_surface.hlsli: the turn a moving surface may take");
    for (const char* file : {"rt_sun_time.hlsl", "rt_lights_time.hlsl", "rt_near_time.hlsl", "rt_clear_time.hlsl", "rt_reflect_time.hlsl"}) {
        const std::string text = shader(file);
        ok &= expect(holds(text, "rt_footprint(g_guide_before,") && (holds(text, "rt_surface_moves(pixel, guide.r, motion)") || holds(text, "normal_before, moves, kRtSameFacing, then)")), file);
    }
    const double facing = constant(same, "kRtSameFacing"), turn = std::cos(30.0 * 3.14159265 / 180.0);
    const auto kept = [&](bool moves) {
        const double best = moves && turn > 0.8 ? 1.0 : turn;  // the taps all face as the limb did: the nearest is each of them
        return best >= facing;
    };
    return ok & expect(kept(true) && !kept(false), "a turn of 30 degrees keeps it, and would lose it");
}

// The opaque layer's surfaces and the composite without what a frame seldom has (the waves' normals; a black hole's lens): those are in
// builds of their own, so each stays small (DUO1/F-036: 91 KB and 278 KB of code for every pixel).
bool the_seldom_is_built_apart() {
    const std::string surface = shader("rt_surface.hlsl"), clear = shader("rt_surface_clear.hlsl"), apply = shader("rt_apply.hlsl"), lens = shader("rt_apply_lens.hlsl");
    return expect(holds(surface, "#define NEBULA_RT_SURFACE_CLEAR 0") && holds(clear, "#define NEBULA_RT_SURFACE_CLEAR 1") && holds(clear, "#include \"rt_surface.hlsl\""),
                  "rt_surface.hlsl: the waves in the clear layer's build") &
           expect(holds(lens, "#define NEBULA_RT_LENS 1") && holds(lens, "#include \"rt_apply.hlsl\"") && holds(apply, "#if NEBULA_RT_LENS"), "rt_apply.hlsl: the lens in a build of its own");
}

// A tint that jumps (rt_sun_tiles.hlsl jump_at): a way that runs off the surface says nothing and the other is asked. Answered for both, the
// planted fault, a leaf's ragged rim showed one ray's noise.
bool a_tints_other_way_is_asked() {
    const std::string at = body(shader("rt_sun_tiles.hlsl"), "float jump_at(");
    return expect(!at.empty() && !holds(at, "return 0.0f;") && holds(at, "return asked ? least : 0.0f;"), "rt_sun_tiles.hlsl: each way is asked for itself");
}

// One light drawn for many (rt_lights.hlsl lamp_shows, rt_shade.hlsli rt_grid_one): however near the chance it is drawn by comes to what it
// shows, the mean is what they all show, for the kept one is shown whole over its own chance. Three lights, the second in shadow, the third's
// highlight four times its body's light and left out of the chance (a broad lobe's, as it once was). Planted: the chance taken for what is shown.
// The chance is what each shows whole, a rough face's highlight too (gold6 D-3: left out of it, a lamp whose wide highlight lay where
// its light on the body was weak was drawn seldom and shown over that small chance, and the street's stones sparkled): the second sum
// below draws by what is shown and its spread about the mean is far under the first's. Planted: the broad highlight left out again.
bool one_light_stands_for_all() {
    const std::string lights = shader("rt_lights.hlsl"), shade = shader("rt_shade.hlsli"), transmit = shader("rt_transmit.hlsl");
    bool ok = expect(holds(lights, "if (!on.shines || facing <= 1e-3f) {") && !holds(lights, "on.broad") && !holds(lights, "kLampBroad") &&
                         holds(lights, "return lays > 0.0f ? lays * g_lamp_on.body + dot(lamp_highlight(g_lamp_on, index, light, place, at, n, false), kLuminance) : 0.0f;") &&
                         holds(lights, "lamp_highlight(on, kept.index, kept.light, kept.place, s.at, s.smooth_, true) * kept.weight"),
                     "rt_lights.hlsl: every highlight is in the draw and in the light shown");
    ok &= expect(holds(body(shade, "bool rt_grid_one("), "light *= sum / rt_lum(light) * rt_lamp_water(place.xyz - at);") && holds(transmit, "lit = rt_grid_one(last.l.h.at,") &&
                     holds(transmit, "lit = rt_grid_whole_light(lamps, k, lamp_self,") && holds(transmit, "rt_grid_whole_took(lamps, light, through);"),
                 "rt_shade.hlsli rt_grid_one: the light drawn carries all of theirs");
    const double chance[3] = {1.0, 2.0, 1.5}, shows[3] = {1.0, 0.0, 2.5}, all = chance[0] + chance[1] + chance[2];
    double mean = 0.0, planted = 0.0;
    std::uint32_t seed = 11u;
    const int tries = 400000;
    for (int n = 0; n < tries; ++n) {
        double sum = 0.0;
        int kept = 0;
        for (int k = 0; k < 3; ++k) {
            seed = seed * 1664525u + 1013904223u;
            sum += chance[k];
            kept = static_cast<double>(seed >> 8u) / 16777216.0 * sum < chance[k] ? k : kept;
        }
        mean += shows[kept] * sum / chance[kept] / tries;
        planted += chance[kept] * sum / chance[kept] / tries;
    }
    // Drawn by what each shows (the highlight in the chance), the same mean with less spread: the chance follows the light.
    const double shown_chance[3] = {shows[0] + 0.0, shows[1] + 0.0, shows[2] + 0.0};
    double by_body = 0.0, by_body_sq = 0.0, by_shown = 0.0, by_shown_sq = 0.0;
    for (int n = 0; n < tries; ++n) {
        double sum = 0.0, sum_shown = 0.0;
        int kept = 0, kept_shown = 0;
        seed = seed * 1664525u + 1013904223u;
        const double u = static_cast<double>(seed >> 8u) / 16777216.0;
        for (int k = 0; k < 3; ++k) {
            sum += chance[k];
            sum_shown += shown_chance[k];
        }
        double run = 0.0, run_shown = 0.0;
        for (int k = 0; k < 3; ++k) {
            run += chance[k] / sum;
            run_shown += shown_chance[k] / sum_shown;
            kept = u >= run ? k + 1 : kept;
            kept_shown = u >= run_shown ? k + 1 : kept_shown;
        }
        kept = std::min(kept, 2);
        kept_shown = std::min(kept_shown, 2);
        const double a = shows[kept] * sum / chance[kept], b = shown_chance[kept_shown] > 0.0 ? shows[kept_shown] * sum_shown / shown_chance[kept_shown] : 0.0;
        by_body += a / tries;
        by_body_sq += a * a / tries;
        by_shown += b / tries;
        by_shown_sq += b * b / tries;
    }
    const double spread_body = std::sqrt(std::max(by_body_sq - by_body * by_body, 0.0)), spread_shown = std::sqrt(std::max(by_shown_sq - by_shown * by_shown, 0.0));
    ok &= expect(std::abs(by_shown - 3.5) < 0.03 && spread_shown < 0.25 * spread_body, "drawn by what each shows: the same light, far less noise");
    return ok & expect(std::abs(mean - 3.5) < 0.03, "their light is what all of them show") & expect(std::abs(planted - all) < 0.03 && std::abs(planted - 3.5) > 0.2, "the chance taken for it is not");
}

// The clear layer's soft sun (rt_sun_soft.hlsl): 7 taps along the rows, then 7 down the columns, bring a penumbra of single rays as near its
// mean as rt_sun_soft's square of 49 does (a fifth more error at most). Planted: one step alone, half again the error and more.
bool two_steps_soften_as_the_square() {
    const std::string soft = shader("rt_sun_soft.hlsl"), transmit = shader("rt_transmit.hlsl"), clear = shader("rt_clear.hlsl");
    bool ok = expect(constant(soft, "kTaps") == 3.0 && holds(soft, "const int2 way = rows ? int2(1, 0) : int2(0, 1);") && holds(soft, "const bool rows = g_pass.y == 1u;") &&
                         holds(soft, "float4(sum / weight, caster)"),
                     "rt_sun_soft.hlsl: the rows, then the columns, the caster handed on");
    ok &= expect(!holds(clear, "rt_sun_soft(") && holds(clear, "v = saturate(g_sun_soft.Load(here).rgb);") && holds(body(transmit, "float3 sun_on_surface("), "g_sun_seen.Load(int3(px, 0)).rgb"),
                 "both passes of the clear layer read the one filter");
    const int side = 160;
    const double penumbra = 24.0, step = 4.0, sigma2 = 0.25 * penumbra * penumbra;
    std::vector<double> raw(side * side), rows(side * side), both(side * side), square(side * side), truth(side * side);
    std::uint32_t seed = 3u;
    const auto lit = [&](int x) { return std::clamp((x - side / 2) / penumbra + 0.5, 0.0, 1.0); };
    for (int n = 0; n < side * side; ++n) {
        seed = seed * 1664525u + 1013904223u;
        truth[n] = lit(n % side);
        raw[n] = static_cast<double>(seed >> 8u) / 16777216.0 < truth[n] ? 1.0 : 0.0;
    }
    const auto filter = [&](const std::vector<double>& in, std::vector<double>& out, bool across, bool down) {
        for (int y = 0; y < side; ++y) {
            for (int x = 0; x < side; ++x) {
                double sum = 0.0, weight = 0.0;
                for (int v = down ? -3 : 0; v <= (down ? 3 : 0); ++v) {
                    for (int u = across ? -3 : 0; u <= (across ? 3 : 0); ++u) {
                        const double dx = u * step, dy = v * step, w = std::exp(-0.5 * (dx * dx + dy * dy) / sigma2);
                        const int tx = std::clamp(x + static_cast<int>(dx), 0, side - 1), ty = std::clamp(y + static_cast<int>(dy), 0, side - 1);
                        sum += w * in[static_cast<std::size_t>(ty * side + tx)];
                        weight += w;
                    }
                }
                out[static_cast<std::size_t>(y * side + x)] = sum / weight;
            }
        }
    };
    filter(raw, rows, true, false);
    filter(rows, both, false, true);
    filter(raw, square, true, true);
    const auto error = [&](const std::vector<double>& v) {
        double sum = 0.0;
        int count = 0;
        for (int y = 16; y < side - 16; ++y) {
            for (int x = side / 2 - 8; x < side / 2 + 8; ++x, ++count) {
                const double d = v[static_cast<std::size_t>(y * side + x)] - truth[static_cast<std::size_t>(y * side + x)];
                sum += d * d;
            }
        }
        return std::sqrt(sum / count);
    };
    return ok & expect(error(both) < 1.2 * error(square), "the two steps are as near as the square") & expect(error(rows) > 1.5 * error(square), "one step alone is not");
}

// What the hot passes no longer ask for (the reductions of 12-19, each where it shows least), and what they must not lose with it.
bool the_hot_passes_ask_for_less() {
    const std::string lights = shader("rt_lights.hlsl"), mirror = shader("rt_reflect.hlsl"), indirect = shader("rt_indirect.hlsl"), near_ = shader("rt_near.hlsl"), sun = shader("rt_sun.hlsl");
    const std::string sharc = shader("rt_sharc.hlsl"), shade = shader("rt_shade.hlsli"), transmit = shader("rt_transmit.hlsl"), clear = shader("rt_clear.hlsl");
    bool ok = expect(holds(lights, "true, place, slot == 0xFFFFFFFFu)") && holds(lights, "const uint asked = rt_part_ultra(kPartLights) ? 3u : 2u;") && holds(lights, "j < asked; ++j"),
                     "rt_lights.hlsl: a light of no body by the plain walk; the neighbours' reservoirs all asked (one alone showed its grain, 12-19), "
                     "Low's too (its own alone flickered on a street of lamps: gold6 D-6)");
    ok &= expect(holds(lights, "min(lights, level >= 2u ? (rt_part_ultra(kPartLights) ? 16u : 8u) : 4u)"), "rt_lights.hlsl: its candidates all drawn, whatever is held (half of them showed their grain, 12-19)");
    ok &= expect(holds(mirror, "look_.faces == 0u && rt_metal_in_metal(look_.h)") && holds(mirror, "rt_sun_solid() |") && holds(near_, "| rt_sun_solid(), o, seed)"),
                 "rt_reflect.hlsl, rt_near.hlsl: a hit's sun by the solid things alone only as rt_sun_solid says");
    // Every lobe shows the shells and the particles on its way, however broad: without them past a roughness of 0.35 Beach Bowl's leaves lost a
    // seventh of their blue (films of 12-19). Planted: the two of them asked by the roughness.
    const auto every_lobe = [](const std::string& text) {
        return holds(text, "g_look_shells = true;") &&
               holds(text, "seen_sum += lobe_weight * mirror_sprites(from, dir, look_.met ? look_.far_ : kReflectReach, cone, look_.added + look_.tint * end);");
    };
    const auto swapped = [](std::string text, const std::string& from, const std::string& to) {
        const size_t at = text.find(from);
        return at == std::string::npos ? std::string() : text.replace(at, from.size(), to);
    };
    const std::string no_shells = swapped(mirror, "g_look_shells = true;", "g_look_shells = roughness < 0.35f;");
    const std::string no_sprites = swapped(mirror, "seen_sum += lobe_weight * mirror_sprites(", "seen_sum += lobe_weight * crisp_sprites(");
    ok &= expect(every_lobe(mirror), "rt_reflect.hlsl: the shells and the particles in every lobe");
    ok &= expect(!no_shells.empty() && !every_lobe(no_shells) && !no_sprites.empty() && !every_lobe(no_sprites), "a lobe without them is told");
    ok &= expect(holds(shade, "if ((g_more.z & kRtHasWater) == 0u) {") && holds(indirect, "rt_water_way(from, dir,"), "rt_indirect.hlsl: no water in the scene, none walked for");
    ok &= expect(holds(near_, "return g_average_before.Load(int3(from, 0)).y < kNearYoung;") && holds(near_, "(g_pass.z & 2u) == 0u || (g_more.z & 2048u) != 0u") && holds(near_, "const float each = 1.0f / float(rays);"),
                 "rt_near.hlsl: one ray where the history is held, the mean over the rays cast");
    ok &= expect(holds(sun, "rt_step_on_triangle(a.item - 1u, own_triangle, s.at, step_, kWithinEdge) * step_;") && holds(sun, "if (rt_part(kPartSun) >= 3u || (g_more.z & 4096u) != 0u)"),
                 "rt_sun.hlsl: the corners read once, and both layers keep the tint and the caustics on their sun's way");
    // What was tried and showed on the films of 12-19 stays as it was: the sun's colour through water, every lamp through glass, three neighbours
    // of the bounce, the faint glints. Planted: the sun by solid things alone whatever the scene, one lamp for glass.
    const auto keeps_colour = [](const std::string& text) { return holds(text, "return (g_more.z & kRtHasWater) == 0u ? kRtShadeSunSolid : 0u;"); };
    const auto whole_in_glass = [](const std::string& text) { return holds(text, "const bool one_lamp = way_kind == kWayWater;") && holds(text, "const uint turns = one_lamp ? 1u : lamps.run.y;"); };
    const auto changed = [](std::string text, const std::string& from, const std::string& to) { return text.replace(text.find(from), from.size(), to); };
    ok &= expect(keeps_colour(shade) && !keeps_colour(changed(shade, "(g_more.z & kRtHasWater) == 0u ? kRtShadeSunSolid : 0u", "kRtShadeSunSolid")), "a scene with water keeps its colour in the mirrored sun");
    ok &= expect(whole_in_glass(transmit) && !whole_in_glass(changed(transmit, "one_lamp = way_kind == kWayWater", "one_lamp = true")) && holds(clear, "(water ? kRtShadeLightOne : kRtShadeLightWhole)"),
                 "one lamp stands for all in water alone");
    ok &= expect(holds(indirect, "rt_part_ultra(kPartIndirect) ? 3u : mode == kModeHigh ? 2u : 1u;") && holds(shade, "if (!(rt_lum(light * glint) > 0.0f)) {"), "the bounce's three neighbours and the faint glints stay");
    ok &= expect(holds(body(sharc, "void sharc_update("), "met = sharc_first(") && !holds(body(sharc, "void sharc_update("), "rt_closest(") && holds(body(sharc, "bool sharc_first("), "where_ = weight.yz;"),
                 "rt_sharc.hlsl: a path's first surface is the pixel's, no ray");
    ok &= expect(holds(transmit, "!rt_eye_under() && rt_item_ring(at) != 0u;") && holds(transmit, "own_met = sheet;") && holds(clear, "g_look_shells = !under_look && (!water || paths.fresnel >= kShellsLeast);") &&
                     constant(clear, "kShellsLeast") == 0.08,
                 "the water's passes: an open sheet's own faces and a faint mirror's shells are not asked");
    // The textures a hit is read with are as they were (a hit's maps at their footprint).
    return ok & expect(constant(shade, "kRtHitTaps") == 4.0, "rt_shade.hlsli: a hit's maps keep their four taps");
}

// The light cache's first surface (rt_sharc.hlsl sharc_first): the pixel's ray met with its triangle's plane stands where the weights say.
// Planted: the second and third corners' weights the other way round.
bool a_paths_first_surface_is_the_pixels() {
    const double a[3] = {-3.0, -1.0, -20.0}, b[3] = {4.0, -2.0, -24.0}, c[3] = {0.5, 5.0, -18.0}, want[2] = {0.3, 0.45};
    double p[3], dir[3], size = 0.0;
    for (int k = 0; k < 3; ++k) {
        p[k] = a[k] * (1.0 - want[0] - want[1]) + b[k] * want[0] + c[k] * want[1];
        size += p[k] * p[k];
    }
    size = std::sqrt(size);
    const auto cross = [](const double u[3], const double v[3], double out[3]) {
        out[0] = u[1] * v[2] - u[2] * v[1], out[1] = u[2] * v[0] - u[0] * v[2], out[2] = u[0] * v[1] - u[1] * v[0];
    };
    const auto dot = [](const double u[3], const double v[3]) { return u[0] * v[0] + u[1] * v[1] + u[2] * v[2]; };
    double ab[3], ac[3], across[3];
    for (int k = 0; k < 3; ++k) {
        dir[k] = p[k] / size, ab[k] = b[k] - a[k], ac[k] = c[k] - a[k];
    }
    cross(ab, ac, across);
    const double far_ = dot(across, a) / dot(across, dir);
    double off[3], one[3], two[3];
    for (int k = 0; k < 3; ++k) {
        off[k] = dir[k] * far_ - a[k];
    }
    cross(off, ac, one);
    cross(ab, off, two);
    const double whole = dot(across, across), v = dot(one, across) / whole, w = dot(two, across) / whole;
    return expect(std::abs(far_ - size) < 1e-9 && std::abs(v - want[0]) < 1e-9 && std::abs(w - want[1]) < 1e-9 && std::abs(w - want[0]) > 0.1, "the pixel's place on its triangle");
}

int main(int argc, char** argv) {
    if (argc > 1) {
        g_root = argv[1];
    }
    bool ok = the_world_cache_is_jittered();
    ok &= metal_reflects_metal();
    ok &= ray_reconstruction_takes_linear_light();
    ok &= the_facing_limit_is_one_number();
    ok &= the_mirror_copy_is_not_traced();
    ok &= the_fog_is_radial();
    ok &= a_painted_light_shows_itself();
    ok &= a_ring_is_never_read_as_the_drawn_mesh();
    ok &= no_ray_starts_past_its_end();
    ok &= transmit_tells_its_pixels_apart_first();
    ok &= a_look_walks_the_blended_once();
    ok &= the_cooks_cutout_states_answer_first();
    ok &= maps_are_read_at_their_footprint();
    ok &= every_traced_draw_has_its_maps();
    ok &= every_surface_takes_the_sun_it_faces();
    ok &= a_settled_light_keeps_its_detail();
    ok &= the_lights_noise_is_told_whole();
    ok &= a_groups_taps_are_its_tiles();
    ok &= a_passes_groups_are_its_grids();
    ok &= a_groups_memory_is_small();
    ok &= a_packed_tile_is_what_it_was();
    ok &= a_hard_shadows_edge_stays_dark();
    ok &= a_traced_mirror_takes_the_skys_place();
    ok &= a_bending_surface_keeps_its_history();
    ok &= the_seldom_is_built_apart();
    ok &= a_tints_other_way_is_asked();
    ok &= one_light_stands_for_all();
    ok &= two_steps_soften_as_the_square();
    ok &= the_hot_passes_ask_for_less();
    ok &= a_paths_first_surface_is_the_pixels();
    ok &= a_new_highlight_is_its_surfaces_mean();
    ok &= ray_tracing_off_compiles_nothing();
    ok &= a_silvered_pane_passes_what_it_does_not_mirror();
    ok &= a_beds_fill_is_by_its_linear_colour();
    ok &= a_beds_rays_leave_by_its_own_normal();
    ok &= the_waters_ray_ends_past_what_is_shown();
    ok &= only_ground_water_hides_whole_is_left_unlit();
    ok &= a_drawn_cell_is_the_smooth_light();
    ok &= a_turned_faces_sun_is_no_sample();
    ok &= the_suns_rays_are_counted_as_taken();
    ok &= a_groups_rays_are_each_traced_once();
    ok &= whole_rows_are_read_wide();
    ok &= a_turned_faces_ray_goes_by_its_body();
    ok &= a_lobes_way_is_drawn_once_for_all();
    ok &= two_sun_rays_are_one_whichever_is_first();
    ok &= a_soap_bubble_sends_back_no_more_than_it_meets();
    ok &= a_reliefs_shadow_is_on_its_highlight();
    ok &= a_pools_froth_is_beside_its_mirror();
    ok &= the_composite_draws_no_light_by_chance();
    ok &= a_shadow_goes_with_its_caster();
    ok &= every_history_forgets_by_one_rule();
    ok &= the_clear_layer_averages_light();
    ok &= a_reflections_history_goes_with_its_surface();
    ok &= a_reflections_two_reads_keep_their_light();
    ok &= a_few_taps_ray_is_bounded_by_all_about_it();
    if (ok) {
        std::cout << "rt shader rules tests passed\n";
    }
    return ok ? 0 : 1;
}
