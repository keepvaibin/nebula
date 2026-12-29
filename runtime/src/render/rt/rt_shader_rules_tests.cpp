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
//   the game's fog lies over no traced picture, and is taken off a glow's (rt_common.hlsli rt_fog_of, rt_fog_distance);
//   a painted material whose light is painted into its art, and every draw of the sky's dome, shows itself in the
//   real-time surface pass (rt_surface.hlsl rt_shows_itself: item word 15 kLookShowsItself, item flag kItemSky): the
//   title screen's far Earth;
//   the clear layer's refraction tells a pixel's work apart before the loop that traces it (rt_transmit.hlsl
//   transmit_takes): each pixel is written by one of transmit, transmit_under, transmit_glass and transmit_fall, the loop runs for the
//   traced alone, and the glass build's class is a constant (its water and falls paths left out of it);
//   a look's leg walks the blended instances once for its shells and its water (rt_shade.hlsli rt_look_shells_met);
//   a cutout's ray asks the cook's states before its alpha map (rt_common.hlsli cutout_there, E2E P1-4);
//   a map is read at its footprint's level, a secondary hit's with several reads (rt_map_bias, kRtHitTaps, E2E P1-7);
//   a hit on a traced ring of water never reads the drawn mesh by the ring's own triangle number, which is past that
//     mesh's end (rt_common.hlsli rt_hit_triangle): on Direct3D 12 that read hung the card;
//   a ray whose start is not a plain number is traced only where its end lies past it (every .hlsl and .hlsli of rt and
//     water): Direct3D 12 and Vulkan both leave a ray that starts past its end undefined.
//   a traced frame's glow is light added to light by the display's own curve (game_bloom.hlsl), every other look's the game's chain.
// Each rule fails when its line in the shader is changed (rt_shader_rules planted faults, the W3 report).
#include "galaxy/render/game_bloom_shape.h"
#include "galaxy/render/pbr/display_transform.h"
#include "galaxy/render/rt/rt_denoiser.h"
#include "galaxy/render/rt/rt_offset.h"

#include <bit>
#include <map>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>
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

// A source file's text with its lines ended by \n alone: a Windows checkout may end them with \r\n, and the rules below look for
// text that goes over a line's end. A file that is not there reads as a failed stream.
std::istringstream source_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    std::istringstream out(std::move(text));
    if (!in.is_open()) out.setstate(std::ios::failbit);
    return out;
}

std::string shader(const char* name) {
    std::istringstream in = source_file(g_root + "/runtime/shaders/rt/" + name);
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
    const std::string ray = shader("rt_reflect_ray.hlsli"), text = ray + shader("rt_reflect.hlsl");  // which rays there are, and what they meet lit
    bool ok = expect(!ray.empty() && text.size() > ray.size(), "rt_reflect.hlsl and its rays are read");
    const double rough = constant(text, "kMetalInMetalRough");
    const double metal = constant(text, "kMetalInMetalMetal");
    ok &= expect(rough > 0.0 && rough <= 0.5, "metal in metal up to a roughness over 0");
    ok &= expect(metal > 0.0 && metal <= 1.0, "metal in metal from a metal share in (0, 1]");
    const std::string test = body(text, "bool rt_metal_in_metal(");
    ok &= expect(holds(test, "kMetalInMetalRough") && holds(test, "kMetalInMetalMetal"), "the test reads both limits");
    const std::string next = body(text, "bool rt_metal_next(");
    ok &= expect(holds(next, "reflect(") && holds(next, "offset_ray_toward(") && holds(next, "rt_closest("),
                 "the bounce is a mirror ray from the metal, started off its face");
    const std::string main_ = body(text, "void reflect_at(uint2 px"), way = body(text, "MirrorRay mirror_ray(uint2 px)");
    ok &= expect(holds(main_, "rt_metal_in_metal(") && holds(main_, "rt_metal_next("), "the pass asks for the bounce");
    // A lobe the body's own light stands for casts no ray: wide and mirroring next to nothing. Never a coat's, whose image is sharp.
    ok &= expect(constant(text, "kDullRough") == 0.65 && constant(text, "kDullLeast") == 0.02 &&
                     holds(way, "if (r.mirrors < kDullLeast && r.made.roughness > kDullRough && !(shares.coat > 0.0f)) {"),
                 "no ray for a dull wide lobe");
    // Below High a mirror ray's hit sends no ray on and asks no lamp's shadow, and a lobe is traced to 0.45 at Medium and 0.25 at Low, whatever it is of.
    // Planted: Medium's lamps shadowed as High's; Medium's lobes traced as far as High's.
    const auto lighter = [](const std::string& text_) {
        return constant(text_, "kTracedRoughMediumPreset") == 0.45 && constant(text_, "kTracedRoughLow") == 0.25 &&
               holds(body(text_, "float traced_rough()"), "g_pass.y >= 2u ? kTracedRoughHigh : rt_part(kPartReflect) >= 2u ? kTracedRoughMediumPreset : kTracedRoughLow;") &&
               holds(body(text_, "bool reflects(float4 material, uint item)"), "(material.r <= traced_rough() || mirror_coated(item));") &&
               holds(text_, "const uint lamp_ray = g_pass.y >= 2u ? kRtShadeLightRay : 0u;");
    };
    const auto planted_in = [&](const std::string& what, const char* to) {
        std::string other = text;
        const std::size_t at = other.find(what);
        return at == std::string::npos ? other : other.replace(at, what.size(), to);
    };
    ok &= expect(lighter(text) && !lighter(planted_in("lamp_ray = g_pass.y >= 2u ?", "lamp_ray = g_pass.y >= 1u ?")) &&
                     !lighter(planted_in("g_pass.y >= 2u ? kTracedRoughHigh", "g_pass.y >= 1u ? kTracedRoughHigh")),
                 "rt_reflect.hlsl: what the presets below High spare");
    // A twin: a polished saucer (0.1, metal 1) bounces, brushed steel past the limit and a painted wall do not.
    const auto bounces = [&](double r, double m) { return m >= metal && r < rough; };
    ok &= expect(bounces(0.1, 1.0) && !bounces(0.6, 1.0) && !bounces(0.1, 0.0), "which hits bounce");
    return ok;
}

// The colour Ray Reconstruction takes is linear HDR, all of it: the tracer writes its picture in the encoding the raster's
// sky and effects are drawn in, by the one display curve, which goes back to light, and one pass turns the whole target into
// light right before the denoiser, one shows it right after. A frame whose tracer wrote plain light beside an encoded sky
// gave the denoiser two encodings in one picture and no display curve after it. The albedo guides are half floats.
bool ray_reconstruction_takes_linear_light() {
    const std::string tone = shader("rt_tone.hlsli");
    bool ok = expect(!tone.empty(), "rt_tone.hlsli is read");
    const std::string curve = body(tone, "float3 rt_tone(float3 c)");
    const std::size_t linear = curve.find("if ((g_more.z & kRtSceneLinear) != 0u) {\n        return light;");
    ok &= expect(linear != std::string::npos && curve.find("return light;", linear + 60u) == std::string::npos,
                 "plain light goes only into a target that holds light");
    ok &= expect(holds(curve, "return rt_display_wide(pbr_display(light, kPbrWidePeak));") && holds(curve, "(g_more.z & kRtToneOpen) != 0u ? pbr_encode_open(light) : pbr_encode_sdr(pbr_display(light, 1.0f))"),
                 "one curve for a standard and an HDR display, going on past white's code for an outside denoiser");
    ok &= expect(constant(tone, "kRtToneOpen") == 2048.0, "kRtToneOpen is the raw-signal bit (2048)");
    const std::string boundary = body(shader("rt_light_boundary.hlsl"), "void main(uint3 id");
    ok &= expect(holds(boundary, "wide ? rt_wide_to_light(c) : pbr_scene_2020(c, 1.0f)"), "the whole target to light");
    ok &= expect(holds(boundary, "c = min(c, max(traced, 1.0f));") && holds(boundary, "traced = lerp(traced, clear.rgb, saturate(clear.a));") &&
                     holds(boundary, "float3 traced = denoise_light(g_added.Load(int3(id.xy, 0)));"),
                 "what effects add ends at white, the tracer's own light past it is kept");
    ok &= expect(holds(boundary, "wide ? rt_light_to_wide(light) : pbr_encode_sdr(pbr_display_2020(light, 1.0f))"),
                 "the denoiser's answer shown once");
    const auto source = [](const char* file) {
        std::istringstream in = source_file(g_root + file);
        std::ostringstream text;
        text << in.rdbuf();
        return text.str();
    };
    for (const char* file : {"/runtime/src/render/streamline_bridge.cpp", "/runtime/src/render/vk/streamline_vk.cpp"}) {
        const std::string rr = body(source(file), "bool evaluate_rr(");
        ok &= expect(holds(rr, "guides.light") && holds(rr, "guides.light_out") && !holds(rr, "in.color") && !holds(rr, "in.output,"),
                     (std::string(file) + ": the denoiser takes and gives light, never the scene's own targets").c_str());
    }
    ok &= expect(holds(shader("rt_reactive.hlsl"), "bias = kBiasCover * saturate(g_reactive[id.xy] / kCoverWhole);"), "the bias follows a blended draw from no alpha up");
    const std::string guides = shader("rt_rr_guides.hlsl");
    ok &= expect(holds(guides, "RT_FORMAT(rgba16f) RWTexture2D<float4> g_diffuse : register(u0);") &&
                     holds(guides, "RT_FORMAT(rgba16f) RWTexture2D<float4> g_specular : register(u1);"),
                 "the albedo guides are half floats (R6)");
    ok &= expect(!holds(body(guides, "void main(uint3 id"), "rt_tone("), "no guide is tone-mapped");
    // The specular albedo is what the composite multiplies the reflection by, the paint's colour under a coat too.
    ok &= expect(holds(shader("rt_reflect_out.hlsl"), "mirror_in_paint(made, shares, mirrors * seen + broad, about)") &&
                     holds(guides, "mirrors = mirror_in_paint(made, shares, mirrors * shown, about) / shown;") &&
                     holds(guides, "specular = lit ? saturate(rr_in_paint("),
                 "the specular albedo is in the paint's colour where the composite's mirror is");
    const auto changed = [](std::string text, const std::string& from, const std::string& to) { return text.replace(text.find(from), from.size(), to); };
    // The albedos and the light in one set of primaries, Rec.2020; Metal's own program in MetalFX's form. Planted: an albedo left in Rec.709.
    const auto one_set = [&boundary](const std::string& of) {
        return holds(of, "rt_finite(float4(pbr_rec709_to_rec2020(specular), 1.0f))") && holds(of, "rt_finite(float4(pbr_rec709_to_rec2020(diffuse), ") &&
               holds(boundary, "const float4 given = rt_finite(float4(light, 1.0f));") && holds(boundary, "const float3 light = max(c, 0.0f);");
    };
    ok &= expect(one_set(guides) && !one_set(changed(guides, "float4(pbr_rec709_to_rec2020(specular), 1.0f)", "float4(specular, 1.0f)")), "the guides and the light are in Rec.2020 together");
    ok &= expect(holds(guides, "#if defined(NEBULA_METAL) && !defined(RT_GUIDES_METALFX)\n#define RT_GUIDES_METALFX 1"),
                 "Metal's guides are MetalFX's: the roughness apart");
    ok &= expect(holds(guides, "RT_FORMAT(r16f) RWTexture2D<float> g_left_alone : register(u4);") &&
                     holds(guides, "g_left_alone[id.xy] = layer && (g_pass.w & 32u) != 0u ? 1.0f : 0.0f;"),
                 "MetalFX's form marks the clear layer its denoiser leaves alone, where it is asked to");
    ok &= expect(holds(guides, "image_at = hit >= kNoOccluder ? kRrFarImage : hit;"), "a sky miss's image is far off, never motionless (R2)");
    ok &= expect(holds(guides, "const float share = image_at > 0.0f ? rr_mirror_share(guide_roughness) * rr_turn_share(turn) : 0.0f;") &&
                     holds(guides, "specular_motion = rr_surface_motion(motion, at, centre);"),
                 "no ray or one of no length: the surface's own motion, never 0 (R3)");
    ok &= expect(holds(guides, "over = guide.a == 0.0f ? 1.0f : rr_layer_share(f);") && holds(guides, "specular = specular * (1.0f - f) + f;") && !holds(guides, "f >= 0.5f"),
                 "under a clear layer the guides go over from one surface to the other with no step");
    ok &= expect(holds(guides, "g_normal_roughness[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);"), "the sky has no roughness");
    ok &= expect(holds(guides, "rr_surface_motion(g_motion2.Load(here), at2, centre)") && !holds(guides, "g_specular_motion[id.xy] = float2(0.0f, 0.0f);"),
                 "the clear layer's guides take its own motion, the sky's the camera's");
    // The sky, its dome's own draws and every surface that shows itself are finished pictures: the guides pass marks them, and the
    // way to light, where all that is drawn over them is in the picture, puts that picture in as their albedo.
    ok &= expect(holds(guides, "sky = named != 0u && (g_items.Load(g_at.x + (named - 1u) * kItemBytes + 4u) & kItemSky) != 0u;") &&
                     holds(guides, "g_diffuse[id.xy] = float4(1.0f, 1.0f, 1.0f, 0.0f);") &&
                     holds(guides, "g_diffuse[id.xy] = rt_finite(float4(pbr_rec709_to_rec2020(diffuse), lit ? sends : layer ? 2.0f : 0.0f));"),
                 "a finished picture is marked, a lit surface and a clear layer are not");
    ok &= expect(holds(boundary, "if (mark == 0.0f) {\n                g_albedo[id.xy] = float4(given.rgb / (1.0f + max(given.r, max(given.g, given.b))), 1.0f);"),
                 "a marked pixel's albedo is its own light, brought under 1");
    // Over an albedo of 0 the denoiser takes sparks and glows for noise. The traced picture's own noise stays out of it.
    ok &= expect(holds(boundary, "const float3 over = max(g_from.Load(int3(id.xy, 0)).rgb - traced, 0.0f);") &&
                     holds(boundary, "const float3 laid = max(glow - 1.0f / 4096.0f, 0.0f) * rt_laid_share(mark);") &&
                     holds(boundary, "g_albedo[id.xy] = rt_finite(float4((g_albedo[id.xy].rgb + laid) / (1.0f + max(laid.r, max(laid.g, laid.b))), 1.0f));"),
                 "what is drawn over a black surface is in the albedo, brought under 1");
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

// No pass lays the game's fog over what it traced; a glow the raster drew is freed of the fog its draw laid. That fog is
// radial (rt_common.hlsli rt_fog_distance): a perspective type's distance is the
// eye-space point's length, the same at a 32:9 picture's corner as at its middle; an orthographic type's the depth along
// the view. Every caller hands the point itself, never its depth.
bool the_air_is_the_one_fog() {
    const std::string common = shader("rt_common.hlsli");
    bool ok = expect(!common.empty(), "rt_common.hlsli is read");
    ok &= expect(holds(common, "return (type & 8u) != 0u ? -eye.z : length(eye);"), "perspective fog measures the point's length");
    ok &= expect(holds(body(common, "float4 rt_fog_of(uint at_item, float3 eye)"), "rt_fog_distance(tint >> 24u, eye)"),
                 "rt_fog_of measures by rt_fog_distance");
    const std::string apply = shader("rt_apply.hlsl");
    const std::string clear = shader("rt_clear.hlsl");
    ok &= expect(holds(apply, "rt_fog_of(g_at.x + (hot_item - 1u) * kItemBytes, glow_at)") &&
                     holds(apply, "freed = hot / max(1.0f - fog.a, 0.05f), laid = -fog.rgb * fog.a * freed;"),
                 "a glow is freed of the fog its draw laid, by the eye-space point");
    // A model's own colour (a fog anchored at it: the player's blinks) is no scene's fog and lies over its traced surface.
    ok &= expect(holds(body(common, "bool rt_fog_own(uint at_item)"), "g_items.Load(block + 20u) != 0u") &&
                     holds(apply, "if (own_item != 0u && rt_fog_own(own_at)) {") &&
                     holds(apply, "shown = lerp(shown, blink.rgb, blink.a);"),
                 "a model's own colour lies over its traced surface");
    for (const char* pass : {"rt_apply.hlsl", "rt_clear.hlsl", "rt_clear_time.hlsl", "rt_reflect_out.hlsl", "rt_tone.hlsli"}) {
        const std::string text = shader(pass);
        ok &= expect(!text.empty() && !holds(text, "lerp(shown, fog.rgb, fog.a)"), "no pass lays the game's fog over what it traced");
    }
    for (const std::string* text : {&apply, &clear}) {
        for (std::size_t at = text->find("rt_fog_of("); at != std::string::npos; at = text->find("rt_fog_of(", at + 1)) {
            const std::string line = text->substr(at, text->find('\n', at) - at);
            ok &= expect(line.find(".z)") == std::string::npos, "no fog call hands a depth along the view");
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

// A traced frame's glow (game_bloom.hlsl): light past the stage's white, its hue kept, added to the scene's light and shown by the
// display's own curve, whose numbers that file holds again (it is compiled alone). No other look takes that way.
bool a_traced_glow_is_light() {
    const std::string text = shader("../../src/render/game_bloom.hlsl");
    const auto same = [&](const char* name, float value) { return std::abs(constant(text, name) - static_cast<double>(value)) < 1e-6; };
    bool ok = expect(same("kShoulder", galaxy::pbr::kPbrShoulder) && same("kHighlight", galaxy::pbr::kPbrHighlight) && same("kWidePeak", galaxy::pbr::kPbrWidePeak) &&
                         same("kRoom", 1.0f - galaxy::pbr::kPbrShoulder) && same("kWhite", galaxy::pbr::pbr_shoulder(1.0f, 1.0f)) &&
                         same("kWideLightMost", galaxy::pbr::kPbrSceneMost),
                     "the glow's curve is the display's");
    ok &= expect(bloom::light_glow(false, false, false) == 0.0f && bloom::light_glow(false, false, true) == 0.0f && bloom::light_glow(true, false, false) == 1.0f &&
                     bloom::light_glow(true, false, true) == 2.0f,
                 "a traced frame's glow alone is light");
    // The halo the game paints about one thing (the normal bloom's own draws: a street lamp's stars, a barrier's band) stays the game's, weaker.
    ok &= expect(bloom::light_glow(true, true, false) == 0.0f && bloom::light_glow(true, true, true) == 0.0f && bloom::glow_share(true, true) >= 0.5f &&
                     bloom::glow_share(true, true) < 1.0f && bloom::glow_share(true, false) == bloom::kGlare && bloom::glow_share(false, true) == 1.0f && bloom::glow_share(false, false) == 1.0f,
                 "a painted halo stays while tracing, and the whole picture's glow is light");
    for (const char* file : {"game_bloom.cpp", "vk/game_bloom_vk.cpp", "mtl/game_bloom_mtl.mm"}) {
        const std::string host = shader((std::string("../../src/render/") + file).c_str());
        ok &= expect(holds(host, "const bool added = additive && light == 0.0f;") && holds(host, "c.sigma[0] = light;") && holds(host, "bloom::light_glow(in.traced, normal, ") && holds(host, "* bloom::glow_share(in.traced, normal)"),
                     "each renderer hands the glow its way");
        // The scene the glow is added to is a picture of its own: left in keep_, the next frame's trade freed it while the card read it.
        ok &= expect(holds(host, ", in, lit_, ") && holds(host, "additive ? lit_"), "the lit scene is no picture the trade frees");
    }
    // Beside a lamp of four whites, at its very edge (half of its glow), black stays under 8 of 255; beside the sun it is a veil one sees.
    // The game's sum, a clamped copy laid on the picture at its own weights, stands at more than ten times that.
    const auto code = [](float light) { return galaxy::pbr::pbr_encode_sdr(galaxy::pbr::pbr_display(galaxy::pbr::float3(light, light, light), 1.0f)).x * 255.0f; };
    const float lamp = code(0.5f * bloom::kGlare * 3.0f), sun = code(0.5f * bloom::kGlare * 15.0f), was = 0.5f * bloom::kLevel1Taps * 42.0f / 255.0f * 255.0f;
    return ok & expect(lamp < 8.0f && sun > 3.0f * lamp && was > 10.0f * lamp, "a lamp glows a little, the sun a lot");
}

// Our air lies between the eye and a thing that shows itself as it does every surface: the game's picture of lava, a lamp
// or a lit sign by what the air lets through, the air's own light added. Without it a far glow stood out of the haze at
// full strength.
bool the_air_lies_before_a_glow() {
    const std::string apply = shader("rt_apply.hlsl");
    const std::size_t at = apply.find("if ((flags & kSurfaceEmissive) != 0u) {");
    bool ok = expect(at != std::string::npos, "rt_apply has a branch for what shows itself");
    const std::string branch = at == std::string::npos ? std::string{} : apply.substr(at, 6000);
    ok &= expect(holds(branch, "air_through = rt_enc(saturate(air.a).xxx);") && holds(branch, "const float3 through = (star ? 1.0f.xxx : pow(saturate(1.0f - (1.0f - saturate(mirror.a)) * shine), 1.0f / 2.2f)) * air_through;") &&
                     holds(branch, "apply_put(id.xy, freed * through, (laid + brighter) * through + mirrored * air_through + haze);") &&
                     holds(branch, "apply_put(id.xy, freed * air_through, (laid + brighter) * air_through + haze);"),
                 "a glow's picture is dimmed by the air and takes the air's light");
    // The coat's mirror over that picture is light on light: added in the display's encoding a dim one bleached a gold star.
    ok &= expect(holds(branch, "const float3 mirrored = rt_tone(body + max(mirror.rgb, 0.0f) * shine * rt_item_lit(hot_flags)) - rt_tone(body);"),
                 "a coat's mirror is added to the picture under it as light");
    return ok;
}

// What lights a wall is what a metal mirrors: a ray that meets no surface takes the lighting sky (the drawn sky and the
// soft glow where that sky is too dim to light by), mirror rays too, so no metal mirrors black space.
bool the_mirrors_meet_the_lit_sky() {
    const std::string shade = shader("rt_shade.hlsli");
    return expect(holds(shade, "float3 rt_sky_light(float3 dir) {") && holds(shade, "return rt_sky_lit(rt_sky_picture(dir), dir);") &&
                      holds(shade, "return rt_sky_lit(rt_dome_drawn(h), "),
                  "a mirror ray's sky is the lighting sky");
}

// A ray that gathers light and meets no thing takes the sky from its picture, along its own way, as a mirror's ray and the path-traced
// reference do. The dome's own ray and the whole read of what it met came to the same light: half the bounce's rays under an open sky paid
// for both. Planted: the dome's ray cast with a picture there; the light of a miss forgotten in the bounce, or in the radiance cache.
bool a_gathered_ray_reads_the_skys_picture() {
    const std::string shade = shader("rt_shade.hlsli"), indirect = shader("rt_indirect.hlsl"), cache = shader("rt_sharc.hlsl");
    const auto casts_none = [](const std::string& text) {
        const std::size_t at = text.find("uint rt_gather(");
        const std::string body = at == std::string::npos ? std::string{} : text.substr(at, 700);
        const std::size_t told = body.find("if (leg != 0u && rt_sky_drawn()) {\n            return kGatherSky;"), cast = body.find("rt_closest(dome ?");
        return told != std::string::npos && cast != std::string::npos && told < cast;
    };
    const auto takes = [](const std::string& text, const char* into) {
        const std::size_t at = text.find("met == kGatherSky) {");
        return at != std::string::npos && holds(text.substr(at, 260), (std::string(into) + " = rt_sky_lighting(rt_sky_light(dir));").c_str()) &&
               text.find("rt_hit_read(", at) != std::string::npos && at < text.find("RtHit h;", at);
    };
    const auto changed = [](std::string text, const std::string& what, const char* to) {
        const std::size_t at = text.find(what);
        return at == std::string::npos ? text : text.replace(at, what.size(), to);
    };
    return expect(casts_none(shade) && takes(indirect, "fresh.light") && takes(cache, "last") &&
                      !casts_none(changed(shade, "if (leg != 0u && rt_sky_drawn()) {", "if (false) {")) &&
                      !takes(changed(indirect, "met == kGatherSky) {", "false) {"), "fresh.light") && !takes(changed(cache, "met == kGatherSky) {", "false) {"), "last"),
                  "a gathered ray that meets nothing reads the sky's picture and casts no second ray");
}

// A bounce ray that meets what the screen shows this frame takes the sun there from the sun's own picture and casts no ray for it, but only
// where that pixel's surface faces the sun: turned away the picture holds 1 with no ray cast, and a wall in its own shade lit the room.
// Planted: the turn not asked; the picture read where no pass wrote it; the ray cast all the same.
bool a_bounce_reads_the_sun_the_screen_shows() {
    const std::string shade = shader("rt_shade.hlsli"), indirect = shader("rt_indirect.hlsl");
    const auto knows = [](const std::string& text) {
        return holds(text, "return dot(n, rt_sun_about(n)) > kSunSeenTurn ? float4(saturate(sun_v.Load(p).rgb), 1.0f) : float4(0.0f, 0.0f, 0.0f, 0.0f);") &&
               holds(text, "if (!rt_sun_traced() || !rt_screen_pixel(guide, h.at, h.slot, h.ns, p)) {") &&
               holds(text, "[branch] if (!(s_rt_sun_seen.a > 0.0f)) {\n                v = rt_hit_sun_by(");
    };
    const auto asks = [](const std::string& text) {
        const std::size_t told = text.find("s_rt_sun_seen = (g_pass.z & 16u) != 0u ? rt_sun_on_screen(g_guide, g_sun_v, h) : float4(0.0f, 0.0f, 0.0f, 0.0f);");
        const std::size_t lit = text.find("fresh.light = rt_hit_radiance_with(h, ");
        return told != std::string::npos && lit != std::string::npos && told < lit;
    };
    const auto changed = [](std::string text, const std::string& what, const char* to) {
        const std::size_t at = text.find(what);
        return at == std::string::npos ? text : text.replace(at, what.size(), to);
    };
    return expect(knows(shade) && asks(indirect) && !knows(changed(shade, "dot(n, rt_sun_about(n)) > kSunSeenTurn ?", "true ?")) &&
                      !knows(changed(shade, "[branch] if (!(s_rt_sun_seen.a > 0.0f)) {", "{")) && !asks(changed(indirect, "(g_pass.z & 16u) != 0u ?", "true ?")),
                  "a bounce takes the sun of what the screen shows from its picture, where that faces the sun");
}

// No ray looks for water that is not on its way (rt_water_on_way: the stage holds some, and the ray comes by the box all of it lies in): each of the
// walks for it alone asks first. A rough mirror's ray walked all the glass of a dry stage for it, one ray more a leg.
bool no_ray_looks_for_water_that_is_not_there() {
    const std::string shade = shader("rt_shade.hlsli");
    const std::string on_way = body(shade, "bool rt_water_on_way(");
    bool ok = expect(holds(on_way, "if ((g_more.z & kRtHasWater) == 0u) {") && holds(on_way, "g_water_low.xyz, g_water_high.xyz);"),
                     "water on a ray's way: some in the stage, and its box by the ray");
    const auto asks_first = [](const std::string& walk) {
        const std::size_t asked = walk.find("rt_water_on_way(origin, dir, "), traced = walk.find("TraceRayInline(");
        return asked != std::string::npos && traced != std::string::npos && asked < traced;
    };
    for (const char* name : {"bool rt_water_nearest(", "float3 rt_water_way(", "RtShellsMet rt_look_shells_met("}) {
        std::string walk = body(shade, name);
        ok &= expect(asks_first(walk), (std::string(name) + ": the water on its way is asked for before a ray").c_str());
        const std::size_t at = walk.find("rt_water_on_way(");
        ok &= expect(at != std::string::npos && !asks_first(walk.replace(at == std::string::npos ? 0u : at, 15u, "true")), "the question forgotten is seen");
    }
    return ok;
}

// A shadow ray is ended by the hardware at the first solid it meets: no ray of a lamp forces every triangle on its way through the shader, and
// what must be asked (a cutout, a lamp's own body) is a candidate by the scene's own marks (rt_walk.h rt_placed_as). The rays that look for
// water alone meet nothing else. Planted: the walk as it was, every hit asked; a lamp's body no longer passed over; water looked for in all
// that blends.
bool a_shadow_ray_ends_by_itself() {
    const std::string common = shader("rt_common.hlsli"), shade = shader("rt_shade.hlsli");
    const auto changed = [](std::string text, const std::string& what, const char* to) {
        const std::size_t at = text.find(what);
        return at == std::string::npos ? std::string() : text.replace(at, what.size(), to);
    };
    const auto ends = [](const std::string& text) {
        const std::string walk = body(text, "bool shadow_walk(float3 origin, float3 direction, float reach, uint mask, uint own, bool body)");
        return holds(walk, "any_own && !body ? RAY_FLAG_FORCE_NON_OPAQUE : any_own || (mask & kMaskCutout) != 0u ? RAY_FLAG_NONE : RAY_FLAG_FORCE_OPAQUE;") &&
               holds(walk, "NEBULA_RAY_QUERY(RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH) query;") &&
               holds(walk, "g_items.Load(at) == own && (!body || (g_items.Load(at + 56u) >> 25u & 1u) != 0u);");
    };
    bool ok = expect(ends(common) && !ends(changed(common, "any_own && !body ? RAY_FLAG_FORCE_NON_OPAQUE", "any_own ? RAY_FLAG_FORCE_NON_OPAQUE")) &&
                         !ends(changed(common, "(!body || (g_items.Load(at + 56u) >> 25u & 1u) != 0u);", "!body;")),
                     "the hardware ends a lamp's shadow ray, which passes the lamp's own body");
    const auto alone = [](const std::string& text) {
        return holds(body(text, "float3 rt_water_way("), "RAY_FLAG_FORCE_NON_OPAQUE, kMaskWater, ray);") &&
               holds(body(text, "bool rt_water_nearest("), "RAY_FLAG_FORCE_NON_OPAQUE, kMaskWater, ray);") &&
               holds(body(text, "RtShellsMet rt_look_shells_met("), "RAY_FLAG_FORCE_NON_OPAQUE, shells ? kMaskBlended : kMaskWater, ray);");
    };
    // Every query of the passes is of one form (rt_query.hlsli), which names the triangles and, where the device has them, the micromaps.
    const std::string form = shader("rt_query.hlsli");
    ok &= expect(holds(form, "#define NEBULA_RAY_QUERY(ray_flags) RayQuery<(ray_flags) | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES, RAYQUERY_FLAG_ALLOW_OPACITY_MICROMAPS>") &&
                     holds(form, "#define NEBULA_RAY_QUERY(ray_flags) RayQuery<(ray_flags) | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES>"),
                 "rt_query.hlsli: the form names the triangles alone");
    for (const char* file : {"rt_common.hlsli", "rt_shade.hlsli", "rt_transmit.hlsl", "rt_clear.hlsl", "rt_surface.hlsl", "rt_mirror_sprites.hlsli", "rt_water_vis.hlsli"}) {
        ok &= expect(!holds(shader(file), "RayQuery<") && holds(shader(file), "NEBULA_RAY_QUERY("), "a pass asks by the one form");
    }
    ok &= expect(alone(shade) && !alone(changed(shade, "RAY_FLAG_FORCE_NON_OPAQUE, kMaskWater, ray);", "RAY_FLAG_FORCE_NON_OPAQUE, kMaskBlended, ray);")),
                 "a ray that looks for water alone meets water alone");
    return ok;
}

// A hit off the screen that only lights something takes the sun's and the lamps' light from its cell of the light cache, and casts no ray for either:
// the cell's second half is added to, held down and let go with the first, the sun is never laid on twice, and no thing that moves, glows or lets light
// through takes it. A mirror takes it only where its lobe is wider there than the cell.
bool a_cell_holds_the_direct_light() {
    const std::string cache = shader("rt_sharc.hlsli"), passes = shader("rt_sharc.hlsl"), indirect = shader("rt_indirect_ray.hlsli") + shader("rt_indirect.hlsl"), mirrors = shader("rt_reflect.hlsl"),
                      shade = shader("rt_shade.hlsli");
    const auto changed = [](std::string text, const std::string& what, const char* to) {
        const std::size_t at = text.find(what);
        return at == std::string::npos ? text : text.replace(at, what.size(), to);
    };
    const auto kept_together = [](const std::string& text) {
        return holds(text, "g_sharc_data_rw.Store4((id.x + kSharcCells) * 16u, uint4(0u, 0u, 0u, 0u));") && holds(text, "direct = RT_SHARC_CELL_AT(id.x + kSharcCells).xyz;") &&
               holds(text, "direct = uint3(float3(direct) * (float(most) / float(samples)) + 0.5f);") && holds(text, "g_sharc_data_rw.Store4((id.x + kSharcCells) * 16u, uint4(direct, 0u));");
    };
    bool ok = expect(kept_together(passes) && !kept_together(changed(passes, "direct = uint3(float3(direct) * (float(most) / float(samples)) + 0.5f);", "")),
                     "the direct light is held to the cell's samples as its other light is");
    ok &= expect(holds(cache, "const uint beside = at + kSharcCells * 16u;") && holds(cache, "RT_SHARC_CELL_AT(s_sharc_at + kSharcCells).xyz) / (kSharcScale * float(s_sharc_held));") &&
                     holds(cache, "if (s_sharc_held < kSharcDirectLeast) {"),
                 "it stands beside its cell, and speaks from eight samples on");
    const auto whole = [](const std::string& text) {
        const std::size_t refused = text.find("if (h.through > 0.0f || (h.item_flags & kItemDynamic) != 0u || h.glows || !rt_sharc_direct(d)) {");
        const std::size_t sun = text.find("s_rt_sun_seen = float4(0.0f, 0.0f, 0.0f, 1.0f);");
        return refused != std::string::npos && sun != std::string::npos && refused < sun;
    };
    ok &= expect(whole(shade) && !whole(changed(shade, "    s_rt_sun_seen = float4(0.0f, 0.0f, 0.0f, 1.0f);", "")), "the sun within it is not laid on a second time");
    ok &= expect(holds(indirect, "whole = !shown && rt_hit_direct_known(h, d);") && holds(indirect, "o, shown || whole, d, seed);"), "a bounce takes it off the screen");
    const auto by_width = [](const std::string& text) {
        return holds(text, "if (s_rt_lobe_wide * look_.far_ > s_sharc_size && rt_hit_direct_known(look_.h, lamps)) {") &&
               holds(text, "s_rt_sun_seen = metal_hit ? sun_known : float4(0.0f, 0.0f, 0.0f, 0.0f);");
    };
    ok &= expect(by_width(mirrors) && !by_width(changed(mirrors, "s_rt_lobe_wide * look_.far_ > s_sharc_size && ", "")) &&
                     holds(cache, "s_sharc_size = rt_sharc_size(min(rt_sharc_level(rt_sharc_world(eye_at)) + coarser, kSharcLevels));"),
                 "a mirror takes it only where its lobe is wider than the very cell that was found");
    return ok;
}

// A black hole bends what stands far behind it. A solid close behind its plane is hardly moved by it and keeps its place, by its own
// pixels and by a bent ray, which starts past it: bent, the end of Bowser's slide beside the hole was drawn where the game's own
// depth holds the sky, and the hole's dust lay over it, half see-through, and its horizon bit a black piece out of it (row 341). The bent picture is laid half over the
// pixel's own only where the two are within a few pixels of each other: further apart, everything showed twice.
bool a_black_hole_leaves_near_solids_in_place() {
    const std::string apply = shader("rt_apply.hlsl");
    const auto right = [](const std::string& text) {
        const std::size_t swallowed = text.find("if (b < r) {"), kept = text.find("if (far_ > 0.0f && far_ - t < kLensNear * r) {");
        return kept != std::string::npos && swallowed != std::string::npos && kept < swallowed && holds(text, "const float3 crossing = t * dir + bent * (kLensNear * r);") &&
               holds(text, "rt_mirror_seen(crossing, bent, ") &&
               holds(text, "share = smoothstep(0.0f, kLensTurn, length(bent - dir) * (far_ > 0.0f ? saturate((far_ - t) / far_) : 1.0f));");
    };
    // The planted faults: near solids bent again, a bent ray that meets them, and the two pictures laid over each other.
    const auto changed = [](std::string text, const std::string& what, const char* to) {
        const std::size_t at = text.find(what);
        return at == std::string::npos ? text : text.replace(at, what.size(), to);
    };
    return expect(right(apply) && !right(changed(apply, "far_ - t < kLensNear * r", "far_ < t")) &&
                      !right(changed(apply, "t * dir + bent * (kLensNear * r)", "t * dir")) &&
                      !right(changed(apply, "share = smoothstep(0.0f, kLensTurn, length(bent - dir) * (far_", "share = ease * (1.0f * (far_")),
                  "rt_apply.hlsl: a solid close behind a black hole stands where it is, and only what is far behind it is bent");
}

// A lava's mirror is outshone by its melt (rt_item_look) in every pass that shades an item: one that takes the closure's share
// itself lays the pale sky over the lava as a milky veil.
bool no_pass_veils_lava() {
    const auto whole = [](const std::string& text) { return text.find("pbr_look(") == std::string::npos; };
    bool ok = true;
    for (const char* name : {"rt_apply.hlsl", "rt_reflect_out.hlsl", "rt_lights.hlsl", "rt_reflect.hlsl", "rt_rr_guides.hlsl", "rt_reference.hlsl",
                             "rt_reference_paths.hlsli", "rt_shade.hlsli", "rt_sharc.hlsl", "rt_transmit.hlsl", "rt_clear.hlsl"}) {
        ok &= expect(whole(shader(name)), (std::string(name) + " takes an item's look from rt_item_look or mirror_look").c_str());
    }
    ok &= expect(holds(shader("rt_material.hlsli"), "return lava_outshines(o);") && holds(shader("rt_mirror.hlsli"), "rt_item_look(g_at.x + (item - 1u) * kItemBytes, made, nv, thickness, bend)"),
                 "both find a lava by its record");
    // Its light is its record's times its picture, whatever its glow row makes of it: a lamp's glow leaves the item's own word empty.
    ok &= expect(holds(shader("rt_material.hlsli"), "if ((w0.y & kRtItemHot) != 0u && !((r.d.w & kPbrNoHeight) == kPbrNoHeight && thick_is_lava(r.d.w))) {"),
                 "a lava that is a lamp as well keeps its own light");
    return ok & expect(!whole("    const PbrLook shares = pbr_look(made, nv, 0.0f, kRtFlat);"), "a pass that takes the closure's whole mirror is refused");
}

// A face of the sky never takes a record, whatever it is made of: it is the game's picture, all of it (its records hold one layer
// of several). Melty Molten's two suns are its sky; as lit lava they stood there as one flat red brown.
bool the_sky_has_no_record() {
    const auto kept = [](const std::string& text) {
        const std::size_t at = text.find("if (slot != kRtMeshNone && !dome) {");
        const std::size_t made = text.find("rt_record_of(registries_, item, material, cut, given, made)");
        return at != std::string::npos && made != std::string::npos && at < made && text.find("slot != kRtMeshNone", at + 30) > made;
    };
    std::istringstream in = source_file(g_root + "/runtime/src/render/core/rt_glue.cpp");
    std::ostringstream text;
    text << in.rdbuf();
    std::string glue = text.str();
    const bool ok = expect(kept(glue), "a draw of the sky's dome is given no record");
    const std::size_t at = glue.find("if (slot != kRtMeshNone && !dome) {");
    if (at != std::string::npos) {
        glue.replace(at, 35, "if (slot != kRtMeshNone && (!dome || !blended)) {");
    }
    return ok & expect(!kept(glue), "one that gives the sky's lava its record is refused");
}

// A sea of lava is seen as bright as it is, but what it gives to other things is bounded and orange: its own radiance, 2.75
// of the stage's white at Freezeflame, flooded the cave's stone salmon pink. Every taker of a hit's light sees the same
// number (the gathered rays, the radiance cache, the far look and the path tracer), or the picture would pump.
bool a_sea_of_lava_gives_bounded_light() {
    const std::string shade = shader("rt_shade.hlsli");
    const std::string paths = shader("rt_reference_paths.hlsli");
    const std::size_t gives_at = shade.find("kRtSeaGives = "), hue_at = shade.find("kRtSeaHue = float3(");
    if (!expect(gives_at != std::string::npos && hue_at != std::string::npos, "the sea's bound and hue are named")) {
        return false;
    }
    const float gives = std::strtof(shade.c_str() + gives_at + std::string("kRtSeaGives = ").size(), nullptr);
    float hue[3] = {};
    const char* at = shade.c_str() + hue_at + std::string("kRtSeaHue = float3(").size();
    for (float& channel : hue) {
        char* end = nullptr;
        channel = std::strtof(at, &end);
        at = end + 2;  // past "f,"
    }
    const float lum = 0.2126f * hue[0] + 0.7152f * hue[1] + 0.0722f * hue[2];
    bool ok = expect(gives > 0.1f && gives <= 0.3f, "a sea gives at most three tenths of the stage's white");
    ok &= expect(std::fabs(lum - 1.0f) < 0.03f && hue[1] > 0.18f * hue[0] && hue[1] < 0.4f * hue[0] && hue[2] < hue[1],
                 "what it gives is orange, not red, and of luminance 1");
    ok &= expect(holds(shade, "const bool sea = (h.item_flags & (kRtItemArea | kRtItemHot)) == (kRtItemArea | kRtItemHot);") &&
                     holds(shade, "return sea ? rt_sea_given(h.emission, h.far) : h.emission;"),
                 "a ray that lights something takes a hot area light's bounded share");
    ok &= expect(holds(shader("rt_sharc.hlsl"), "return rt_hit_emission(h, true);") && holds(shader("rt_indirect.hlsl"), "fresh.light = rt_hit_emission(h, true);"),
                 "the radiance cache and the far look take the same number");
    ok &= expect(holds(paths, "sent = lighting && !h.listed ? rt_hit_emission(h, true) : h.emission * (h.listed ? shows : 1.0f);") &&
                     holds(paths, "sent = lighting && !h.listed ? rt_hit_emission(h, true) : s.emission * (h.listed ? shows : 1.0f);"),
                 "so does the path tracer's lighting path");
    return ok;
}

// Gold with a glow of its own (a coin, a ? coin, a Power Star) shows it as a share of the stage's white, in its own
// colour: as cd/m2 it was lost under any stage's white, and the coins of a night sky's planets mirrored that sky olive.
bool a_gold_collectible_shows_its_own_colour() {
    const std::string material = shader("rt_material.hlsli");
    bool ok = expect(holds(material, "static const float kRtGoldShareNits = 70.0f;") && holds(material, "return nits / kRtGoldShareNits * f0;"),
                     "a gold row's 0.5 (50 cd/m2 in the record) is seven tenths of the stage's white, in the gold's colour");
    ok &= expect(holds(material, "m.s.emission = pbr_own_metal(r) && rt_coin_metal(m.s.f0) ? rt_gold_glow(max(m.s.emission.r, max(m.s.emission.g, m.s.emission.b)).xxx, m.s.f0) : rt_glow_shown(m.s.emission, w0.y);") &&
                     holds(material, "return f0.r > 2.0f * f0.b;"),
                 "a coin's metal (gold, or the violet of a purple coin) takes it, every other record its share of white (rt_glow_shown)");
    // The Grand Star is such a gold, as bright as a lamp.
    ok &= expect(holds(material, "- 0.5f) / 0.7f);") && holds(material, "const float even = violet ? 0.4f : 0.15f + lamp * (0.1f + 1.6f * rim * rim);"),
                 "a gold past half the stage's white glows at its rims, a coin by its lamp from above");
    return ok;
}

// A part the game holds switched off (the Observatory's, before a Grand Star lights it) is dark slate: no colour and no light of its own,
// but never one black, on which Mario threw no shadow; its metal and its glass keep a dim mirror.
bool a_part_switched_off_is_slate() {
    const std::string material = shader("rt_material.hlsli"), shade = shader("rt_shade.hlsli"), clear = shader("rt_clear.hlsl"), apply = shader("rt_apply.hlsl");
    const auto number = [&material](const std::string& name) {
        const std::size_t at = material.find(name + " = ");
        return at == std::string::npos ? -1.0f : std::strtof(material.c_str() + at + name.size() + 3u, nullptr);
    };
    bool ok = expect(number("kItemOffShade") >= 0.14f && number("kItemOffShade") <= 0.20f, "it keeps 14 to 20 hundredths of its art's brightness");
    ok &= expect(number("kItemOffShine") >= 0.4f && number("kItemOffShine") < 1.0f, "its mirror is dimmer, and there");
    ok &= expect(holds(material, "s.albedo = lerp(dot(s.albedo, luma) * kItemOffShade * kItemOffHue, s.albedo, m.lit);"), "its colour is its brightness alone");
    ok &= expect(holds(shade, "h.emission *= m.lit;"), "it gives no light");
    ok &= expect(number("kItemOffPane") > 0.0f && holds(clear, "kItemOffPane * kItemOffHue * (sun * v + sky) + (mirror_rgb * r + glint) * kItemOffShine"),
                 "a glass deck is the same slate under the sun and the sky");
    ok &= expect(!holds(clear, "colour *= view == 0u ? rt_item_lit"), "no pane is multiplied to black");
    ok &= expect(!holds(apply, "off_grey"), "nothing is painted over the lit slate");
    return ok;
}

// How strongly a thing glows is one number (glow_face.rs): the record's emission, a share of the stage's white. A ray that meets a
// lamp and the eye's pixel of it both take it through rt_glow_shown; the eye's, whose picture is the game's and stops at white, gets
// what is over white on top. By the stage's cd/m2 the mirror of a window was twenty times white and the window itself white.
bool a_glow_is_one_number_seen_and_mirrored() {
    const std::string material = shader("rt_material.hlsli"), apply = shader("rt_apply.hlsl"), surface = shader("rt_surface.hlsl");
    bool ok = expect(!material.empty() && !apply.empty() && !surface.empty(), "the shaders are read");
    ok &= expect(holds(material, "static const float kGlowWhite = 100.0f, kGlowMost = 3.0f;") &&
                     holds(material, "return nits / kGlowWhite * min(1.0f, most / max(bright, 1e-6f));") &&
                     holds(material, "const float most = (item_flags & kRtItemBeing) != 0u ? 1.0f : kGlowMost"),
                 "a record's 100 is the stage's white, at most three times it, a being's at most white");
    std::istringstream cook_in = source_file(g_root + "/crates/nebula-import/src/cook/glow_face.rs");
    std::ostringstream cook;
    cook << cook_in.rdbuf();
    ok &= expect(holds(cook.str(), "pub const WHITE_CD: f32 = 100.0;") && holds(cook.str(), "pub const SOURCE_MOST: f32 = 3.0;"),
                 "the cook writes by the same white and the same most");
    ok &= expect(!holds(material, "m.s.emission / rt_white()"), "no record's light is divided by the stage's cd/m2");
    const std::string over = body(apply, "float glow_over(uint item)");
    ok &= expect(holds(over, "rt_glow_shown(pbr_shared_exponent(g_items.Load((named & ~kRtRecordFlag) * 64u + 40u)), flags)"),
                 "the eye's pixel reads the same word by the same rule");
    ok &= expect(holds(apply, "brighter = max(rt_tone(own) - rt_tone(own / over), 0.0f);") &&
                     holds(apply, "(laid + brighter) * air_through + haze);"),
                 "a lamp's picture gets what its light is over white, by the display's curve");
    ok &= expect(holds(surface, "const float shines = lava || m.gold || off || rt_lit_by_place(m) ? 0.0f : max(m.s.emission.r, max(m.s.emission.g, m.s.emission.b));"),
                 "whether a surface shows itself is its material's, one answer for all its pixels");
    ok &= expect(holds(shader("rt_shade.hlsli"), "return h.emission * rt_hot_seen(h);") &&
                     holds(body(shader("rt_shade.hlsli"), "float rt_hot_seen(RtHit h)"), "max(1.0f / (most * most * kRtEmissionMost), 1.0f)"),
                 "a sun is no darker in a mirror than the picture the eye sees; what it gives stays its glow's");
    return ok;
}

// A crystal in a cave takes the cave's light: what lights a gem from about is the light held about its face, not the
// open sky it cannot see, which lit every facet alike and made the stone flat.
bool a_gem_takes_the_light_about_it() {
    const std::string walk = shader("rt_transmit.hlsl");
    return expect(holds(walk, "const float3 about = max(rt_sharc_find_smooth(at, n, rt_sky_mean()), 0.0f);"),
                  "a gem's light from about is the light held at its face");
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
    std::istringstream record_in = source_file(g_root + "/runtime/src/render/core/rt_record.h");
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
    ok &= expect(holds(pixel, "const bool shows_itself = star || (!lava && !off && rt_shows_itself(class_, shines, w3.w, w0.y));"),
                 "the surface pass asks it of item word 15 and the item's flags (word 1), of all but lava, whose light is its own picture");
    ok &= expect(holds(pixel, "const bool sky = (w0.y & kItemSky) != 0u;") &&
                     holds(pixel, "const uint shine = sky || (w0.y & kRtItemHot) != 0u ? 0u : star ? 1u : g_items.Load(at + 92u) >> 16u & 255u;") &&
                     holds(pixel, "class_ = rt_surface_class(star ? kClassPainted : class_, shows_itself, shine);") &&
                     holds(pixel, "(shows_itself ? kSurfaceEmissive : 0u)"),
                 "its class and its emissive flag follow it; the dome takes no coat, nor does a sun (the last fight's was salmon under a mirrored sky)");
    ok &= expect(holds(pixel, "const bool star = !sky && !second && rt_star(at);") && holds(pixel, "rough = star ? kRtStarCoat : rough;"),
                 "a star's body shows itself in every stage's light, under a clear coat (the Grand Star was brown at Gateway)");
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
    ok &= expect(holds(body(common, "float3 let_through_from("), "if ((g_more.z & kRtHasTints) == 0u) {\n        return float3(1.0f, 1.0f, 1.0f);"),
                 "the sun is not asked what it passes through in a scene with nothing that takes its light");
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
            std::istringstream in = source_file(entry.path());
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

// The clear layer's refraction (rt_transmit.hlsl): whether a build traces a pixel is asked (transmit_takes) before the loop that traces it.
// Inside the loop, a pixel with no clear surface paid the loop's set-up: 9.7 ms of transmit a frame over Sand Clock on Apple's M6 at
// 2560x1440. Each class has its build, and its tiles, here and in rt_clear.hlsl, which reads no T of a class with none and
// empties the pixels of no class once, in the build that runs over every tile of the layer.
bool transmit_tells_its_pixels_apart_first() {
    const std::string text = shader("rt_transmit.hlsl");
    bool ok = expect(!text.empty(), "rt_transmit.hlsl is read");
    const std::string takes = body(text, "bool transmit_takes(uint3 id)");
    ok &= expect(holds(takes, "if (g_guide.Load(here).a != 0.0f && item != 0u) {") && holds(takes, "takes = klass == kBuildClass;") &&
                     holds(text, "kBuildClass = RT_TRANSMIT_PIXELS == 3 ? kClassGlass : RT_TRANSMIT_PIXELS == 4 ? kClassWaterFoam : kClassWater;") &&
                     holds(text, "kBuildTiles = RT_TRANSMIT_PIXELS == 0 ? kTilesAny : RT_TRANSMIT_PIXELS == 3 ? kTilesGlass : RT_TRANSMIT_PIXELS == 4 ? kTilesFall : kTilesWater;"),
                 "each build's pixels and tiles: water, seen from over it or from under it, glass, falls");
    const std::string clear = shader("rt_clear.hlsl"), clear_pixel = body(clear, "void clear_pixel(uint3 id");
    ok &= expect(holds(clear, "kBuildClass = RT_CLEAR_PIXELS == 2 ? kClassGlass : RT_CLEAR_PIXELS == 3 ? kClassWaterFoam : kClassWater;") &&
                     holds(clear, "kBuildTiles = RT_CLEAR_PIXELS == 2 ? kTilesGlass : RT_CLEAR_PIXELS == 3 ? kTilesFall : kTilesAny;") &&
                     holds(clear_pixel, "if ((RT_CLEAR_PIXELS == 1 && !refracts) || (klass == kBuildClass && through.a == 0.0f)) {") &&
                     holds(clear_pixel, "if (klass != kBuildClass) {\n        return;"),
                 "no T of another class is read, and each pixel is written by one build");
    ok &= expect(takes.find("return ") == takes.rfind("return "), "one exit (each early return is another OpSwitch)");
    const std::string pixel = body(text, "void transmit_pixel(uint3 id, bool lone)");
    ok &= expect(holds(pixel, "#else\n    const uint klass = kBuildClass;"),
                 "a build's class is a constant (read from the item, it traced Freezeflame's ice 3.5 times slower)");
    ok &= expect(text.find("fall_place(rt_wave_world") == text.rfind("fall_place(rt_wave_world") &&
                     holds(pixel, "[branch] if (foam && !flecks) {") && holds(pixel, "sea's\n            fp = fall_place(rt_wave_world(s.at));"),
                 "the stage's falls are gone through for a fall's pixels alone");
    const std::string main_ = body(text, "void main(uint3 group : SV_GroupID, uint3 within : SV_GroupThreadID)");
    const std::size_t told = main_.find("const bool mine = transmit_takes(id);");
    const std::size_t loop = main_.find("[loop] for (uint n = (traced & 1u) != 0u ? 0u : 1u; n < ((traced & 2u) != 0u ? 2u : 1u); ++n) {");
    ok &= expect(told != std::string::npos && loop != std::string::npos && told < loop && holds(main_, "if (also) {\n        theirs = transmit_takes(partner);"),
                 "told apart before the loop, which runs for the traced alone, a lone partner with them");
    ok &= expect(main_.find("transmit_pixel(") != std::string::npos && main_.find("transmit_pixel(") == main_.rfind("transmit_pixel("),
                 "one call: the body inlined once");
    return ok;
}

// The rolling rock's ruby (a deep stone) is polished round and looked into: its mirror, its highlights and its view through lie on its smooth
// shape, so a few small highlights glide over it as it rolls (by the triangles' own normals each flashed white by itself), and inside stand the
// large planes at its back, two deep, each one even pane of the stone's own red by its own normal.
bool a_deep_stone_is_looked_into() {
    const std::string clear = shader("rt_clear.hlsl"), transmit = shader("rt_transmit.hlsl"), common = shader("rt_common.hlsli");
    const std::string mirror = body(clear, "void clear_pixel(uint3 id"), through = body(transmit, "void transmit_pixel(uint3 id, bool lone)");
    bool ok = expect(holds(mirror, "const float3 n = crystal && !deep ? facet : dot(s.smooth_, look) < 0.0f ? s.smooth_ :") &&
                         holds(through, "const float3 n_eye = crystal && !deep_stone ? facet : dot(s.smooth_, look) < 0.0f ? s.smooth_ :"),
                     "a deep stone's mirror and its view through are by its smooth shape, every other cut stone's by its facets");
    ok &= expect(!holds(common, "rt_deep_cut") && !holds(mirror, "rt_deep_cut") && !holds(through, "rt_deep_cut"), "it is not cut finer than its mesh");
    // The skin: small highlights, none of them on the rim, and no closed line round it.
    const std::size_t from = mirror.find("if (deep && !under_look) {"), to = mirror.find("} else if (crystal && !under_look", from == std::string::npos ? 0u : from);
    const std::string skin = from == std::string::npos || to == std::string::npos ? std::string() : mirror.substr(from, to - from);
    ok &= expect(holds(skin, "r += max(g_sun_light.rgb, 0.0f) * deep_shine(n, look, dir);") && !holds(skin, "rt_studio"),
                 "its highlights are its own small ones: the studio's box and strip lay across it as a bent bright line");
    const double sharp = constant(clear, "kDeepSparkSharp");
    ok &= expect(std::pow(std::cos(5.0 * 3.14159265 / 180.0), sharp) < 0.25 && std::pow(std::cos(10.0 * 3.14159265 / 180.0), sharp) < 0.01, "the sun's spark is a small one");
    const std::string shine = body(clear, "float3 deep_shine(float3 n, float3 look, float3 dir)");
    ok &= expect(holds(shine, "side, float2(0.19f, 0.085f))") && holds(shine, "side, float2(0.15f, 0.10f))") && holds(shine, "return spots * smoothstep(0.15f, 0.4f, c) +"),
                 "the studio's two ovals are small and stay off its rim");
    ok &= expect(constant(clear, "kDeepRim") <= 0.25 && holds(shine, "* smoothstep(0.80f, 0.96f, where_);"), "its rim is dark, with a bright line only where the light stands");
    // Inside: the first plane met and the one it sends the look back to, each by its own normal, in the stone's own hue.
    ok &= expect(holds(through, "met.n = dot(h.ng, dir) < 0.0f ? h.ng : -h.ng;") && holds(through, "if (segment >= min(inside_segments, 2u)) {") &&
                     holds(through, "dir = reflect(dir, met.n);"),
                 "two planes deep, each one pane");
    ok &= expect(holds(through, "passed = gem_hue(placed_cast) * gem_in_scatter(s.at, n_eye, look, lerp(sun_v, 1.0f, kDeepOpen)) * deep_light(n_eye, look, went_in, stone[0], stone[1]);"),
                 "what is seen inside is of its own hue, never white");
    // The brightest pane (its share 1, toward the light, past the critical angle) against the darkest, and neither brighter than what lights it.
    const std::string light = body(transmit, "float deep_light(float3 n, float3 look, float3 in_, StonePlane first, StonePlane second)");
    const double first = constant(transmit, "kDeepFirst"), second = constant(transmit, "kDeepSecond"), dark = constant(transmit, "kDeepDark");
    ok &= expect(holds(light, "kDeepFirst * lerp(0.06f, 1.0f, first.own * sqrt(first.own)) * lerp(0.4f, 1.6f,") &&
                     holds(light, "kDeepSecond * second.own * second.own * second.own * lerp(0.3f, 1.6f,"),
                 "each pane by its own share and how it stands to the light");
    ok &= expect((dark + first) / (dark + first * 0.06) > 4.0 && dark + first * 1.6 * 1.7 + second * 1.6 < 1.0, "its panes stand dark and bright against each other");
    return ok;
}

// A ball of glass has a white rim by its row's shine, squared (in through the skin and out again): the class's own, 1, keeps it whole, so the
// approved glass balls are as they were, and the globe as big as a planet (rt_census.rs PLANET_GLOBES, 0.25) has a sixteenth. A crystal's is its own.
bool a_glass_rim_goes_by_its_shine() {
    const std::string clear = shader("rt_clear.hlsl"), mirror = body(clear, "void clear_pixel(uint3 id");
    bool ok = expect(constant(clear, "kRimWhite") == 1.0 && holds(mirror, "const float skin = saturate(rt_optics(at).shine);\n        r = max(r, glass_rim(c, turn, sun + sky) * (skin * skin));"),
                     "the rim is the class's own times the row's shine squared, never more than whole");
    ok &= expect(holds(shader("rt_common.hlsli"), "o.shine = shine != 0u ? float(shine - 1u) / 254.0f * 16.0f : 1.0f;"), "a row that names no shine has the class's own, 1");
    return ok;
}

// The clear layer's passes run on the tiles rt_primary_vis.hlsl lists (rt_clear_tiles.hlsli): however many there are and whatever a group
// covers, the rows of groups it counts take every listed tile's every pixel. A twin of the two, a row of tiles 32 long; planted: a row
// counted only once it is full.
bool the_clear_tiles_are_all_taken() {
    const std::string tiles = shader("rt_clear_tiles.hlsli"), vis = shader("rt_primary_vis.hlsl");
    bool ok = expect(holds(tiles, "kTileRow = 32u;") && holds(tiles, "kTilesAny = 0u, kTilesWater = 1u, kTilesGlass = 2u, kTilesFall = 3u, kTileKinds = 4u;") &&
                         holds(tiles, "kTileCountBytes = 40u;") && holds(tiles, "clear_tile(kind, group.y / parts.y * kTileRow + group.x / parts.x)") &&
                         holds(tiles, "(tile * parts + group % parts) * 8u + within"),
                     "the lists as the walk knows them (rt_walk.h RtClearTiles)");
    // A block's tiles are listed together, by the last of them to tell what it holds: one atomic word a kind has both.
    ok &= expect(constant(tiles, "kTileBlock") == 4.0 && holds(vis, "if (told >> 16u != held.x * held.y || listed == 0u) {") &&
                     holds(vis, "held = min(tiles - block * kTileBlock, kTileBlock)") && holds(vis, "if (flat == 0u && g_pass.x != 0u && all(group.xy < tiles)) {") &&
                     holds(vis, "g_tile_counts.Store4(block_words(group.xy / kTileBlock, tiles.x), uint4(0u, 0u, 0u, 0u));"),
                 "every tile tells its block, and the block's last lists them");
    // The filter over time empties a tile the layer has left: its picture is drawn over the scene.
    ok &= expect(constant(vis, "kTileBlocksMost") == 16384.0 && holds(vis, "kTileKinds * (kTileCountBytes + 4u * kTileBlocksMost) + 4u * block_at(block, width)") &&
                     holds(vis, "g_tile_counts.Store(held, g_tile_counts.Load(held) << 16u);") && holds(vis, "const bool left = held_before(group.xy, s_kinds != 0u, tiles);") &&
                     holds(vis, "s_kinds | (left || g_pass.z != 0u ? 1u << kTilesAny : 0u)") &&
                     holds(shader("rt_clear_time.hlsl"), "const uint3 id = clear_tile_thread(kTilesAny, group.xy, local.xy, false);"),
                 "a tile the clear layer has left is listed once more");
    ok &= expect(holds(vis, "rows = (at + listed + kTileRow - 1u) / kTileRow - (at + kTileRow - 1u) / kTileRow;") && holds(vis, "uint4(0u, kTileRow, 0u, 1u)") && holds(vis, "uint3(kTileRow, 0u, 1u)") &&
                     holds(vis, "uint3(2u * kTileRow, 0u, 1u)") && holds(vis, "counts + 8u, rows") && holds(vis, "counts + 20u, 2u * rows") && holds(vis, "counts + 32u, 2u * rows"),
                 "the tiles that begin a row count its groups");
    const auto taken = [](unsigned listed, unsigned across, unsigned down, bool late) {  // groups a tile
        std::vector<unsigned> parts(listed, 0u);
        const unsigned rows = late ? listed / 32u : (listed + 31u) / 32u;
        for (unsigned y = 0u; y < rows * down; ++y) {
            for (unsigned x = 0u; x < 32u * across; ++x) {
                const unsigned at = y / down * 32u + x / across;
                if (at < listed) {
                    parts[at] |= 1u << (y % down * across + x % across);
                }
            }
        }
        return std::all_of(parts.begin(), parts.end(), [&](unsigned got) { return got == (1u << across * down) - 1u; });
    };
    for (const unsigned listed : {0u, 1u, 31u, 32u, 33u, 32400u}) {
        ok &= expect(taken(listed, 1u, 1u, false) && taken(listed, 1u, 2u, false) && taken(listed, 2u, 2u, false), "every listed tile is taken whole");
        ok &= expect(listed % 32u == 0u || !taken(listed, 2u, 2u, true), "a last row left out is seen");
    }
    return ok;
}

// A look's leg walks the blended instances once (rt_shade.hlsli rt_look_shells_met): its shells and, where the leg
// asks for it, its nearest water face by rt_water_nearest's own test, the nearest shells kept (the walk ends at a face farther than
// every shell it holds once those are four and the water, if asked for, is nearer too). Walked once for the shells and again for the water, Freezeflame's clear pass took 48 ms a frame on Apple's
// M6 at 2560x1440, 42 in one walk.
bool a_look_walks_the_blended_once() {
    const std::string text = shader("rt_shade.hlsli");
    bool ok = expect(!text.empty(), "rt_shade.hlsli is read");
    const std::string met = body(text, "RtShellsMet rt_look_shells_met(float3 origin, float3 dir, float to_t, bool water_wanted, float water_from)");
    ok &= expect(holds(met, "if (!(to_t > 0.0f)) {") && holds(met, "if (!shells && !water_wanted) {"), "no ray where neither can be met");
    ok &= expect(holds(met, "if (water_wanted && at_t >= water_from && at_t < s.w_t && rt_water_candidate(item, origin, dir, at_t)) {"),
                 "the nearest water face by rt_water_nearest's test, from its start");
    ok &= expect(holds(met, "if (!(at_t < s.t[slot])) {") && !holds(met, "query.Abort();"),
                 "the shells kept are the nearest, whatever order the walk offers them in");
    // Planted: ended with the water still to find.
    const auto ends = [](const std::string& walk) {
        return holds(walk, "if (!(at_t < s.t[slot])) {\n                if (!water_wanted || s.w_t <= at_t) {\n                    query.CommitNonOpaqueTriangleHit();");
    };
    std::string early = met;
    const std::size_t asked = early.find("if (!water_wanted || s.w_t <= at_t) {");
    ok &= expect(ends(met) && asked != std::string::npos && !ends(early.erase(asked, 37u)), "and the ray ends where no farther face can count");
    ok &= expect(holds(body(text, "bool rt_water_nearest(float3 origin"), "if (!rt_water_candidate(candidate, origin, dir, at_t)) {"),
                 "rt_water_nearest takes the same faces");
    const std::string look = body(text, "RtLook rt_look(float3 from");
    ok &= expect(holds(look, "shells = rt_look_shells_met(origin, dir, met ? t : leg_reach, water_wanted, leg == 0u ? kWaterLayer : 0.0f);") &&
                     holds(look, "water_ = water_known ? shells.water"),
                 "the leg's water is the shells' walk's where it asked for it");
    return ok;
}

// A surface blended only for the game's fade (rt_paint.h rt_fade_drawn) is judged once a frame, before the raster draws: the raster's list
// of solids names it, and the tracer's scene takes the same list. Judged by one of them alone, a dome room was a wall no pixel named or a
// picture no ray met.
bool a_surface_that_fades_is_one_solid_for_both() {
    std::istringstream in = source_file(g_root + "/runtime/src/render/core/rt_glue.cpp");
    std::ostringstream text;
    text << in.rdbuf();
    const std::string glue = text.str();
    const std::size_t judged = glue.find("fading_solid(list.items[i], p);\n                        if (drawn != core::RtFadeDraw::Blended) {\n"
                                         "                            rt_->frame_solid_site.push_back(i);");
    const std::size_t scene = glue.find("void RenderCore::rt_scene_items("), end = glue.find("\n}\n", scene);
    const std::size_t taken = glue.find("!program_written(drawn_by.desc.vertex) && rt_solid_site(i)", scene);
    const std::size_t blend = glue.find("const bool blended = (drawn_state & kRtBlendBits) != 0u", scene);
    bool ok = expect(judged != std::string::npos && judged < scene, "the raster's list of solids names a surface that only fades");
    ok &= expect(taken != std::string::npos && taken < blend && blend < end && glue.compare(glue.find("? ", taken), 67, "? core::rt_solid_state(core::rt_near_side(drawn_by.desc.state))\n   ") == 0,
                 "and the tracer's scene takes it from there, before it asks what is blended");
    return ok;
}

// A whole one the game draws after the tracer's point is drawn before it (rt_paint.h RtFadeDraw::Early), and there alone. In the game's own
// order the first dome's star floor and most of the kitchen were laid over the traced picture as the game paints them.
bool a_whole_surface_after_the_point_is_drawn_before_it_once() {
    const auto read = [](const char* file) {
        std::istringstream in = source_file(g_root + file);
        std::ostringstream text;
        text << in.rdbuf();
        return text.str();
    };
    const std::string glue = read("/runtime/src/render/core/rt_glue.cpp"), walk = read("/runtime/src/render/core/draw_walker.cpp");
    const auto in_body = [](const std::string& all, const char* of, const std::string& what) {
        const std::size_t from = all.find(of), end = all.find("\n}\n", from), at = all.find(what, from);
        return from != std::string::npos && at != std::string::npos && at < end ? at : std::string::npos;
    };
    constexpr auto none = std::string::npos;
    bool ok = expect(in_body(glue, "void RenderCore::rt_review_hidden(", "if (drawn == core::RtFadeDraw::Early) {\n                            rt_->frame_early_items.push_back(i);") != none,
                     "a whole surface the game draws after the point is listed to be drawn before it");
    const char* const point = "void RenderCore::walk_opaque_end(";
    const std::size_t early = in_body(walk, point, "\n    rt_draw_early();"), traced = in_body(walk, point, "\n    rt_scene_end(pass);");
    ok &= expect(early != none && traced != none && early < traced, "it is drawn before the tracer reads the depth and the names");
    ok &= expect(in_body(walk, "void RenderCore::walk_draw_items(", "scene_picture && (rt_early_walk_ ? !rt_early_item(i) : rt_early_drawn_ && rt_early_item(i))") != none,
                 "and not a second time at its own place, over the traced picture");
    ok &= expect(in_body(glue, "void RenderCore::rt_scene_items(", "const bool later = after && !rt_early_item(i);") != none,
                 "the tracer's scene takes it as what is drawn before the point");
    ok &= expect(in_body(glue, "std::uint64_t RenderCore::rt_replay_state(", "&rt_->frame_early_items") != none &&
                     walk.find("key.flags |= rt_early_drawn_ ? 512u : 0u;") != none,
                 "and a recorded pass is walked again when the list changes");
    return ok;
}

// A gravity light's volume marks where the pull holds, through walls: a lamp's beam in its place is shadowed by the wall it
// comes to from behind, and the last fight's pale discs were gone. The game names the volume, the renderer makes no beam of it.
bool a_gravity_lights_volume_is_no_lamps_beam() {
    const auto read = [](const char* file) {
        std::istringstream in = source_file(g_root + file);
        std::ostringstream text;
        text << in.rdbuf();
        return text.str();
    };
    const auto kept = [](const std::string& glue, const std::string& light, const std::string& drawer) {
        const std::size_t from = glue.find("RenderCore::rt_light_volumes("), end = glue.find("\n}\n", from), at = glue.find("(block.flags & NEBULA_BLOCK_REACH) != 0u ||", from);
        return from != std::string::npos && at < end && light.find("mLightVolume->mReach = true;") != std::string::npos &&
               drawer.find("site.setReach();") != std::string::npos;
    };
    const std::string glue = read("/runtime/src/render/core/rt_glue.cpp"), light = read("/native/petari/src/Game/MapObj/GravityLight.cpp"),
                      drawer = read("/native/petari/src/Game/LiveActor/VolumeModelDrawer.cpp");
    std::string beamed = glue;
    const std::size_t at = beamed.find("(block.flags & NEBULA_BLOCK_REACH) != 0u ||");
    if (at != std::string::npos) beamed.erase(at, 43u);
    return expect(kept(glue, light, drawer), "a gravity light's volume keeps the game's own draws") &
           expect(!kept(beamed, light, drawer), "planted: made a lamp's beam it is seen");
}

// A solid the game draws after the tracer's point (its indirect bucket) stands in no depth the tracer reads: it hides the glass behind it
// by the first interface's own depth, and names nothing there. A caged globe showed through a tunnel's wall. Planted: it is not drawn.
bool a_solid_drawn_late_hides_the_glass_behind_it() {
    std::istringstream in = source_file(g_root + "/runtime/src/render/core/rt_glue.cpp");
    std::ostringstream text;
    text << in.rdbuf();
    std::string glue = text.str();
    const auto kept = [](const std::string& code) {
        const std::string drawn = body(code, "void RenderCore::rt_water_vis(");
        return holds(code, "if (later && !blended && !second) {") && holds(code, "rt_->frame_later_solids.push_back(i);") &&
               holds(code, "rt_->frame_later_solids.clear();") && holds(drawn, "rt_water_vis_items_.push_back(solid);") &&
               holds(drawn, "rt_->frame_vis_items[solid] = 0u;") && holds(drawn, "if (!rt_->frame_water_clear) {") &&
               holds(code, "rt_->frame_water_clear = rt_->frame_water_clear || water_body || rt_class_water(look_class);");
    };
    const bool ok = expect(kept(glue), "rt_glue.cpp: a solid drawn late is in the first interface and names nothing");
    std::string wet = glue;
    const std::size_t gate = wet.find("if (!rt_->frame_water_clear) {");
    if (gate != std::string::npos) wet.replace(gate, 31u, "{");
    const std::size_t at = glue.find("rt_water_vis_items_.push_back(solid);");
    if (at != std::string::npos) glue.erase(at, 37u);
    return ok & expect(!kept(glue), "planted: left out of the first interface it is seen") &
           expect(!kept(wet), "planted: drawn there in a frame with water, the water's picture changes");
}

// A goo's body is drawn by its near side, its flat lines before it left out: by its far wall, as the game has it, what stands in the goo
// was seen bare. Raster, rays and the walk's own state all ask rt_near_side. Planted: the raster's form keeps the far wall.
bool a_goo_is_drawn_by_its_near_side() {
    std::istringstream in = source_file(g_root + "/runtime/src/render/core/rt_glue.cpp");
    std::ostringstream text;
    text << in.rdbuf();
    std::string glue = text.str();
    const auto kept = [](const std::string& code) {
        std::size_t asked = 0u;
        for (std::size_t at = code.find("rt_solid_site(i) ? core::rt_near_side(program.state)"); at != std::string::npos; at = code.find("rt_solid_site(i) ? core::rt_near_side(program.state)", at + 1u)) ++asked;
        return asked == 2u && holds(code, "desc.state = core::rt_solid_state(core::rt_near_side(desc.state));") && holds(code, "goo_hull(list.items[i])");
    };
    const bool ok = expect(kept(glue), "rt_glue.cpp: a goo's body is its near side to the raster and to every ray");
    const std::size_t at = glue.find("core::rt_near_side(desc.state)");
    if (at != std::string::npos) glue.replace(at, 30u, "desc.state");
    return ok & expect(!kept(glue), "planted: drawn by its far wall it is seen");
}

// Under a clear coat a mirror's picture fainter than the paint's own light takes the paint's colour: a green wall in the shade wore the
// pale floor as a grey veil. Its coat's sharp highlight is not in it, and white or black paint keeps the picture's colours. Planted: it is.
bool a_faint_mirror_over_paint_takes_its_colour() {
    const std::string own = body(shader("rt_mirror.hlsli"), "float3 mirror_in_paint(");
    std::string out = shader("rt_reflect_out.hlsl");
    const auto laid = [](const std::string& text) { return holds(text, "mirror_in_paint(made, shares, mirrors * seen + broad, about) + sharp,"); };
    bool ok = expect(holds(own, "saturate(4.0f * own / max(own + seen, 1e-6f)) * (1.0f - s.metalness)") && holds(own, "o.coat > 0.0f ?") &&
                         holds(own, "pbr_hue(s.albedo), faint)"),
                     "rt_mirror.hlsli: by how faint it is, under a coat, on no metal");
    ok &= expect(laid(out), "rt_reflect_out.hlsl: the coat's sharp highlight stays the sun's");
    const std::size_t at = out.find("mirrors * seen + broad, about) + sharp,");
    if (at != std::string::npos) out.replace(at, 39u, "mirrors * seen + broad + sharp, about),");
    ok &= expect(!laid(out), "planted: the highlight in the paint's colour is seen");
    // A planet that lights a stage lays no highlight on paint: a Chain Chomp's black was grey all over. Planted: it does.
    const auto kept = [](const std::string& text) {
        return holds(text, "const float shines = rt_body_wide(g_sun.w) ? made.metalness : 1.0f;") && holds(text, "g_sun_light.rgb * v * shines, broad");
    };
    ok &= expect(kept(out), "rt_reflect_out.hlsl: a wide body's highlight is metal's alone");
    const std::size_t taken = out.find(" * v * shines,");
    if (taken != std::string::npos) out.replace(taken, 14u, " * v,");
    return ok & expect(!kept(out), "planted: a planet's highlight on paint is seen");
}

// A written shader is told from a model's program in one place (program_table.h program_written), by its number: two in five of all hashes
// have the bit as well. Every file of the renderer is read; the bit may be set in a new name, or taken off where the number is wanted.
bool the_written_shaders_bit_is_asked_for_in_one_place() {
    std::size_t files = 0u, helpers = 0u;
    bool ok = true;
    for (const char* folder : {"/runtime/include/galaxy", "/runtime/src", "/native/host"}) {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(g_root + folder)) {
            const std::string name = entry.path().filename().string(), kind = entry.path().extension().string();
            if (!entry.is_regular_file() || (kind != ".h" && kind != ".cpp" && kind != ".mm" && kind != ".hpp") || name == "rt_shader_rules_tests.cpp") {
                continue;
            }
            std::istringstream in = source_file(entry.path());
            std::ostringstream text;
            text << in.rdbuf();
            const std::string all = text.str();
            ++files;
            for (std::size_t at = all.find("& NEBULA_PROGRAM_SITE"); at != std::string::npos; at = all.find("& NEBULA_PROGRAM_SITE", at + 1u)) {
                if (name == "program_table.h") {
                    ++helpers;
                } else {
                    std::cerr << name << " asks for the bit alone\n";
                    ok = false;
                }
            }
        }
    }
    ok = expect(ok, "a written shader is told from a model's program by program_written, never by the bit two in five hashes have");
    ok &= expect(files > 100u && helpers == 1u, "and the renderer's files were read, the one place that asks among them");
    std::istringstream in = source_file(g_root + "/runtime/src/render/core/pipelines_d3d12.cpp");
    std::ostringstream text;
    text << in.rdbuf();
    const std::string drawn = text.str();
    const std::size_t key = drawn.find("std::uint64_t cache_hash("), old = drawn.find("if (desc.vertex >> 63u != 0u && !program_written(desc.vertex)) {", key);
    ok &= expect(key != std::string::npos && old != std::string::npos && old < drawn.find("\n}\n", key),
                 "a pipeline whose layout grew shorter by that has a name of its own in the driver's library, which never replaces one");
    return ok;
}

// The paint a surface wears (rt_paint.h, rt_shade.hlsli): the words and the flag say the same on both sides; the surface pass and a sharp
// mirror lay it before any light, only in a frame that holds some; a layer is laid as the game's own blend lays it, the farthest first;
// and a stain keeps no sun from what it lies on.
bool a_surface_wears_its_paint() {
    const std::string common = shader("rt_common.hlsli"), shade = shader("rt_shade.hlsli"), surface = shader("rt_surface.hlsl");
    const auto host = [](const char* name) {
        std::istringstream in = source_file(g_root + "/runtime/src/render/core/" + name);
        std::ostringstream text;
        text << in.rdbuf();
        return text.str();
    };
    const std::string walk = host("rt_walk.h"), paint = host("rt_paint.h");
    bool ok = expect(!common.empty() && !shade.empty() && !surface.empty() && !walk.empty() && !paint.empty(), "the paint's sources are read");
    ok &= expect(holds(common, "static const uint kRtHasPaint = 1u << 27u;") && holds(walk, "inline constexpr std::uint32_t kRtHasPaint = 1u << 27u;"),
                 "the frame's flag is one bit on both sides");
    ok &= expect(holds(common, "kItemPaintCover = 120u, kItemPaint = 124u;") && holds(paint, "kRtItemPaintCoverWord = 30u, kRtItemPaintWord = 31u;"),
                 "item words 30 and 31 are its cover and its blend");
    ok &= expect(holds(shade, "kPaintOver = 1u, kPaintTimes = 2u, kPaintPlus = 3u;") && holds(paint, "{ None, Over, Times, Plus };"),
                 "the blends are numbered alike");
    ok &= expect(holds(surface, "if ((g_more.z & kRtHasPaint) != 0u && !second && !shows_itself) {"),
                 "the surface pass lays it where a frame holds some, on a surface that takes light");
    const std::size_t laid = surface.find("\n            rt_painted_on(rt_paint_layers("), taken = surface.find("\n            colour = rt_lin(painted);");
    ok &= expect(laid != std::string::npos && taken != std::string::npos && laid < taken && taken < surface.find("p.material = float4(rough, paint.metal,") &&
                     taken < surface.find(" : colour), own_colour);"),
                 "and what it makes of the colour and the shine is what the pass writes");
    ok &= expect(holds(body(common, "float3 let_through_from("), "class_ == kClassTranslucent && g_items.Load(at + kItemPaint) == 0u"),
                 "a stain keeps no sun from its surface");
    const std::string lay = body(shade, "void rt_painted_lay(");
    ok &= expect(holds(lay, "p.keep *= by;") && holds(lay, "p.add *= by;") && holds(lay, "p.add += base * cover;") && holds(lay, "p.keep *= 1.0f - cover;") &&
                     holds(lay, "p.add = lerp(p.add, base, cover);"),
                 "times, plus and over are laid as the raster blends them");
    ok &= expect(holds(body(shade, "RtPainted rt_paint_layers("), "for (uint left = n; left != 0u; --left)"), "the farthest layer goes on first");
    const std::string look = body(shade, "RtLook rt_look(float3 from, float3 dir, float reach, float cone, uint clear_faces, bool sky)");
    ok &= expect(holds(look, "rt_painted_on(painted, h.base, h.roughness, h.metal);"), "what a sharp mirror shows has its paint on");
    for (const char* mirror : {"rt_reflect.hlsl", "rt_clear.hlsl"}) {
        const std::string text = shader(mirror);
        const std::size_t asks = text.find("#define RT_LOOK_PAINT 1"), reads = text.find("#include \"rt_shade.hlsli\"");
        ok &= expect(asks != std::string::npos && reads != std::string::npos && asks < reads, "both mirror passes ask for it");
    }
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
    std::istringstream walk_in = source_file(g_root + "/runtime/src/render/core/rt_walk.h");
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
    std::istringstream glue_in = source_file(g_root + "/runtime/src/render/core/rt_glue.cpp");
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

// An upscaler shows more pixels than are traced, so a map read at the traced pixel's level is softer than the raster's,
// whose programs take log2(traced / shown) off the level (draw_walker.cpp): the tracer takes the same step (g_fall.z).
bool an_upscalers_textures_are_read_at_the_shown_size() {
    const auto source = [](const char* path) {
        std::istringstream in = source_file(g_root + path);
        std::ostringstream text;
        text << in.rdbuf();
        return text.str();
    };
    const std::string shade = shader("rt_shade.hlsli");
    const std::string walk = source("/runtime/src/render/core/rt_walk.cpp");
    const std::string glue = source("/runtime/src/render/core/rt_glue.cpp");
    bool ok = expect(holds(body(shade, "float4 rt_map(uint word, float2 uv, float4 steps, float bias, float4 none, uint taps)"),
                           "log2(longer / ratio) + bias + g_fall.z"),
                     "a map's level takes the upscaler's step");
    ok &= expect(holds(walk, "o.fall_scatter / water::kFallStrandWay, in.texture_level, 0.0f};"), "g_fall.z is the frame's texture step");
    ok &= expect(holds(glue, "in.texture_level = scene_mip_bias_;"), "the traced frame takes the raster's frame bias");
    return ok;
}

// Metal compiles its programs in a fast mode unless told not to, and in it a black hole's bent rays lost colours by whole
// cells of 8 by 4 pixels: its program is compiled as its text states.
bool the_black_holes_program_keeps_its_arithmetic() {
    std::istringstream in = source_file(g_root + "/runtime/src/render/mtl/rt_mtl_backend.mm");
    std::ostringstream read;
    read << in.rdbuf();
    const std::string text = read.str();
    return expect(text.find("const bool stated = index == static_cast<unsigned>(RtShader::ApplyLens);") != std::string::npos &&
                      text.find("kRtShaders[index].threads, label, why, stated);") != std::string::npos &&
                      text.find("options.mathMode = MTLMathModeSafe;") != std::string::npos,
                  "Metal compiles the black hole's program as its text states, not in its fast mode");
}

// Every draw a ray meets has its maps, whatever the raster did with it: the two places that read a draw's table walk it
// first (rt_draw_maps.h; the walk itself on the registries' tables: gpu_sampler_tests.cpp), and no class of draw is left out.
bool every_traced_draw_has_its_maps() {
    std::istringstream glue_in = source_file(g_root + "/runtime/src/render/core/rt_glue.cpp");
    std::ostringstream glue_text;
    glue_text << glue_in.rdbuf();
    const std::string glue = glue_text.str();
    const std::string sprites = body(glue, "void RenderCore::rt_mirror_sprites(");
    const std::size_t items_at = glue.find(" RenderCore::rt_scene_items(");
    bool ok = expect(!sprites.empty() && items_at != std::string::npos, "rt_mirror_sprites and rt_scene_items are read");
    const std::size_t sprite_walk = sprites.find("core::rt_walked_table(registries_, item.textures, walk_table);");
    ok &= expect(sprite_walk != std::string::npos && sprite_walk < sprites.find("core::rt_table_map(maps, slot, kRtMapIndex, kRtNoMap)") &&
                     sprites.find("list_pairs") == std::string::npos,
                 "a mirrored particle's table is walked before its maps are read");
    if (items_at != std::string::npos) {
        const std::size_t walk = glue.find("core::rt_walked_table(registries_, item.textures, [this]", items_at);
        const std::size_t map = glue.find("draw_map_of(registries_, item, drawn_material)", items_at);
        const std::size_t site = glue.find("site_maps.list_pairs", items_at);
        const std::size_t record = glue.find("rt_record_of(registries_, item, material", items_at);
        ok &= expect(walk != std::string::npos && map != std::string::npos && site != std::string::npos && record != std::string::npos && walk < map &&
                         walk < site && walk < record,
                     "a traced draw's table is walked before its map, a code-drawn part's or its surface record is read");
        // On every device: the walk stands as a statement of its own, under no condition (Metal's solids kept no maps out of sight).
        const std::size_t statement = walk == std::string::npos ? walk : glue.rfind('\n', walk);
        std::string before = statement == std::string::npos ? std::string{} : glue.substr(0, statement);
        while (!before.empty()) {
            const std::size_t line = before.rfind('\n') + 1u;
            if (before.find("//", line) != before.find_first_not_of(' ', line)) {
                break;
            }
            before.resize(line == 0u ? 0u : line - 1u);
        }
        ok &= expect(!before.empty() && before.back() == ';', "a traced draw's table is walked whatever the device and the draw's class");
    }
    return ok;
}

// E2E P0-6: a stage between two wide suns across from each other (Melty Molten's lava) lights every surface by the one it
// faces (rt_frame.hlsli rt_sun_about): by one alone, the ground Mario starts on there had its back to it and took none.
// No surface's shading reads g_sun.xyz itself; the air alone does, and the filter's width, the same either way.
bool every_surface_takes_the_sun_it_faces() {
    const std::string frame = shader("rt_frame.hlsli");
    std::istringstream walk_in = source_file(g_root + "/runtime/src/render/core/rt_walk.h");
    std::ostringstream walk_text;
    walk_text << walk_in.rdbuf();
    const std::string walk = walk_text.str();
    bool ok = expect(holds(frame, "static const uint kSunBothWays = 1u << 23u;") && holds(walk, "kRtSunBothWays = 1u << 23u;"), "one bit on both sides");
    ok &= expect(holds(shader("rt_common.hlsli"), "static const uint kRtHasBubbles = 1u << 28u;") && holds(walk, "kRtHasBubbles = 1u << 28u;"), "the bubbles' bit on both sides");
    // The frame word's (g_more.z) named bits are each their own, over the files that name them: on bit 22 the flag was
    // rt_tone.hlsli's kRtSceneLinear too, and Melty Molten's picture went to the target without its display curve.
    const std::string named = frame + shader("rt_tone.hlsli") + shader("rt_common.hlsli") + walk;
    const std::string_view names[] = {"kSunBothWays", "kRtSceneLinear", "kRtSceneWide", "kRtToneOpen", "kRtCountItems", "kRtFarGlow", "kRtUnderWater", "kRtLandingCue", "kRtNoGlowLight", "kRtLongGap", "kRtHasWater", "kRtHasPaint", "kRtHasBubbles"};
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
                       "return rt_body_way(rt_sun_axis(), g_sun.w, (g_more.z & kSunBothWays) != 0u, n);"),
                 "both suns, each by its part over the surface's horizon (rt_reference_tests.cpp: the sum itself); with one sun, that one");
    // A body that fills a part of the sky: every shadow ray goes to the part of it that lights the surface, never over its flat disc.
    for (const auto& [file, asked] : {std::pair{"rt_sun.hlsl", "rt_body_wide(g_sun.w) ? rt_sun_ray_about(a.face, u) : within(a.way, g_sun.w, u);"},
                                      {"rt_shade.hlsli", "rt_body_wide(g_sun.w) ? rt_sun_ray_about(h.ns, u) :"},
                                      {"rt_reference.hlsl", "rt_body_wide(g_sun.w) ? rt_sun_ray_about(s.smooth_, on_disc) :"},
                                      {"rt_volume.hlsl", "rt_body_wide(g_sun.w) ? rt_body_any(g_sun.xyz, g_sun.w, u) :"}}) {
        ok &= expect(holds(shader(file), asked), (std::string(file) + ": a wide body's shadow ray goes to the part of it that lights the place").c_str());
    }
    for (const char* file : {"rt_sun.hlsl", "rt_apply.hlsl", "rt_reflect_out.hlsl", "rt_clear.hlsl", "rt_reference.hlsl", "rt_reference_paths.hlsli",
                             "rt_shade.hlsli", "rt_surface.hlsl", "rt_transmit.hlsl"}) {
        const std::string text = shader(file);
        ok &= expect(holds(text, "rt_sun_about(") && !holds(text, "g_sun.xyz"), (std::string(file) + ": its surfaces by the sun they face").c_str());
    }
    return ok;
}

}  // namespace

// The walk dispatches the groups a pass's own size asks for (rt_walk.h kRtNodes' grid against the shader's numthreads): a group of 16 x 16
// on a grid of 8 x 8 runs every pixel four times over, one of 8 x 8 on a grid of 16 x 16 leaves three quarters of the picture unwritten.
// Planted: each grid taken for the other. And the filters over time read their five by five from the group's tile: each tap's element is
// the one the fill wrote from that tap's pixel, each element written once; planted: a margin of one.
bool a_passes_groups_are_its_grids() {
    std::istringstream in = source_file(g_root + "/runtime/src/render/core/rt_walk.h");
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
        const bool sun = walk.compare(at, 15u, "{RtShader::Sun,") == 0;  // the one pass over the clear tiles by 16 x 16 (rt_walk.cpp)
        const int asked = grid == "TilePairs" ? 32 : grid == "Tiles" || (grid == "ClearTiles" && sun) ? 16 : grid == "Pixels" || grid == "ClearTiles" ? 8 : 0;
        if (asked == 0) {
            continue;
        }
        std::string file = "rt";
        for (const char c : walk.substr(at + 11u, end - at - 11u)) {
            file += c >= 'A' && c <= 'Z' ? std::string("_") + static_cast<char>(c - 'A' + 'a') : std::string(1u, c);
        }
        // (The reference's is transmit's own main.)
        file = file == "rt_transmit_reference" ? "rt_transmit" : file;
        const std::string text = shader((file + ".hlsl").c_str());
        // (rt_lines.hlsl: a thread has four pixels; rt_line_group.hlsli: one in each quarter of two tiles.)
        const int side = side_of(text) * (holds(text, "group.xy * 16u") ? 2 : holds(text, "line_gather(group.xy, flat, ") ? 4 : 1);
        ++nodes;
        wide += asked >= 16 ? 1 : 0;
        wrong += side != asked ? 1 : 0;
        told += side != (asked == 8 ? 16 : 8) ? 1 : 0;
        if (side != asked) {
            std::printf("%s: groups of %d on a grid of %d\n", file.c_str(), side, asked);
        }
    }
    bool ok = expect(nodes >= 30 && wide >= 3 && wrong == 0 && told == nodes, "every pass's groups are the size its grid dispatches");
    return ok;
}

// The tracer filters no signal of the opaque picture itself: no file, no row of the shader table and no node of such a filter is there, and the lamps' light is not
// written a second time for the next frame.
bool the_tracer_filters_no_signal() {
    bool ok = true;
    const std::string table = shader("shaders.tsv");
    std::istringstream in = source_file(g_root + "/runtime/src/render/core/rt_walk.h");
    const std::string walk((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto gone = [&](const std::string& name) { return shader(("rt_" + name + ".hlsl").c_str()).empty() && !holds(table, ("\n" + name + "\t").c_str()); };
    for (const char* name : {"near", "near_time", "indirect_up", "lights_time", "lights_variance", "lights_space", "spec_space", "reflect_time", "reflect_space", "denoise_gradient",
                             "denoise_confidence", "denoise_postblur", "denoise_preblur", "denoise_temporal", "denoise_blur", "denoise_blur_last", "denoise_short", "sun_tiles", "sun_time",
                             "sun_blur", "signals_light"}) {
        ok &= expect(gone(name), name);
    }
    ok &= expect(!gone("raw_hold") && !gone("clear_time"), "what the tracer keeps is told from what is gone");
    return ok & expect(!walk.empty() && !holds(walk, "LampsSeen") && !holds(shader("rt_apply.hlsl"), "g_lamps_seen"), "the lamps' light is written for the next frame once, in the light shown");
}

// The sky and the background are culled by groups in the pass that holds the raw signals (rt_surface_groups.hlsli): it reads the group's word before anything else of
// the picture, and does all its work, the tile's reads too, behind it; the surface pass writes the word where a pixel shows a surface. Planted: the tile read first.
bool the_sky_costs_the_denoiser_one_read() {
    bool ok = true;
    const auto culls = [](const std::string& text) {
        const std::string pass = body(text, "void main(uint3 id");
        const std::size_t asks = pass.find("surface_group(group.xy)");
        std::size_t reads = std::string::npos;
        for (const char* read : {".Load(", "tile_read(", "rays_read("}) {
            reads = std::min(reads, pass.find(read));
        }
        // (The barriers stand outside every branch: at the main's own depth.)
        int depth = 0;
        bool level = true;
        for (std::size_t at = 0; at < pass.size(); ++at) {
            depth += pass[at] == '{' ? 1 : pass[at] == '}' ? -1 : 0;
            level = level && (pass.compare(at, 32u, "GroupMemoryBarrierWithGroupSync(") != 0 || depth == 1);
        }
        return holds(text, "#include \"rt_surface_groups.hlsli\"") && asks != std::string::npos && asks < reads && level;
    };
    for (const char* file : {"rt_raw_hold.hlsl"}) {
        const std::string text = shader(file);
        std::string late = text;
        const std::size_t asks = late.find("surface_group(group.xy)");
        ok &= expect(asks != std::string::npos && culls(text) && !culls(late.replace(asks, 23u, "(g_guide.Load(int3(id.xy, 0)).a != 0.0f && surface_group(group.xy))")), (std::string(file) + ": a group without a surface is left at its first read").c_str());
    }
    const std::string surface = body(shader("rt_surface.hlsl"), "void main(uint3 thread"), word = shader("rt_surface_groups.hlsli");
    ok &= expect(holds(surface, "[branch] if (!second && p.guide.a != 0.0f) {") && holds(surface, "g_surface_groups[id.xy / 8u] = g_more.y;"), "rt_surface.hlsl: a group with a surface is told so");
    return ok & expect(holds(word, "return !rt_group_left(g_more.y, g_surface_groups.Load(int3(int2(group), 0)), g_pass.y != 0u);"), "rt_surface_groups.hlsli: one word a group");
}

// A history lasts as many seconds at any frame rate (rt_history.hlsli rt_lasts): each length is a count of frames at 60 pictures a second and is asked
// for through rt_lasts everywhere. As bare counts, which this test once demanded, a memory lasted a second at 30 pictures a second and trailed, and an
// eighth of one at 240 and smoothed half as much. (What was wrong with a metal's colours kept for 120 frames at 240 is told by the fast average since.)
// Planted: a bare count.
bool a_history_is_as_long_at_any_rate() {
    const char* const lengths[] = {"kRtSlowFrames", "kMostLightM", "kLampsSure", "kMostUltraM"};
    const auto in_time = [&](const std::string& text) {
        std::string code;  // without its comments
        for (std::size_t at = 0; at < text.size();) {
            const std::size_t end = std::min(text.find('\n', at), text.size()), note = std::min(text.find("//", at), end);
            code += text.substr(at, note - at) + "\n";
            at = end + 1u;
        }
        for (const char* length : lengths) {
            for (std::size_t at = code.find(length); at != std::string::npos; at = code.find(length, at + 1u)) {
                const std::size_t line = code.rfind('\n', at) + 1u, end = code.find('\n', at);
                const std::string of = code.substr(line, end - line);
                if (!holds(of, "static const float ") && !holds(of, "rt_lasts(")) {
                    std::printf("a length by the picture: %s\n", of.c_str());
                    return false;
                }
            }
        }
        return !text.empty();
    };
    bool ok = true;
    for (const char* file : {"rt_history.hlsli", "rt_denoise_common.hlsli", "rt_lights.hlsl", "rt_lights_reuse.hlsli", "rt_indirect_ray.hlsli", "rt_indirect.hlsl", "rt_signals.hlsl"}) {
        const std::string text = shader(file);
        ok &= expect(in_time(text) && !in_time(text + "\nfloat f() { return kRtSlowFrames; }"), (std::string(file) + ": its lengths are times").c_str());
    }
    ok &= expect(holds(shader("rt_volume.hlsl"), "float(turns) / rt_history_scale()") && holds(shader("rt_sharc.hlsl"), "float(g_sharc.w) * rate"), "the air's and the radiance cache's too");
    const std::string history = shader("rt_history.hlsli");
    return ok & expect(constant(history, "kRtSlowFrames") == 30.0 && constant(shader("rt_lights_reuse.hlsli"), "kMostLightM") == 20.0,
                       "at 60 pictures a second thirty frames, and a lamp's twenty");
}

// What stands beside a pixel is no light of its own. A glowing pixel has no bounce sample (written as a white one it was mixed into the lit pixels beside
// it, a pale halo along every glowing edge). Planted: written as a white one.
bool no_neighbour_stands_in_for_the_pixel() {
    const std::string indirect = shader("rt_indirect_ray.hlsli") + shader("rt_indirect_trace.hlsl") + shader("rt_indirect.hlsl");
    const auto none = [](const std::string& text) {
        return holds(text, "kSurfaceEmissive) == 0u;\n    if (!r.lit) {") && holds(text, "RtRayHit hit = rt_ray_none(kRayNone);") && holds(text, "[branch] if (ray.lit) {") &&
               holds(text, "if (hit.kind == kRayNone) {\n        write_nothing(id, -1.0f);") && !holds(text, "write_nothing(id, kNoOccluder);");
    };
    std::string white = indirect;
    const std::size_t at = white.find("write_nothing(id, -1.0f);");
    return expect(at != std::string::npos && none(indirect) && !none(white.replace(at, 25u, "write_nothing(id, kNoOccluder);")), "rt_indirect.hlsl: a glowing pixel hands no light to those beside it");
}

// Every light of a pixel is added once. The lamps' highlights leave rt_lights.hlsl over what the surface mirrors and rt_reflect_out.hlsl
// multiplies the one specular signal by that once; the one diffuse signal holds the lamps' and the bounce's light, and the composite adds no lamp
// beside it; a hit the screen shows takes that light and none of the grid's lamps after it. Planted: the lamps added again beside it.
bool each_light_is_counted_once() {
    const std::string lights = shader("rt_lights.hlsl"), out = shader("rt_reflect_out.hlsl"), apply = shader("rt_apply.hlsl");
    bool ok = expect(holds(lights, "/ max(pbr_mirrors(on.look), 1e-3f),") && holds(lights, "rt_in_its_colour(pbr_light_mirror(lit, wide, v, l), on.look.mirror)"),
                     "rt_lights.hlsl: the highlight over what the surface mirrors, each lobe in the colour it mirrors");
    std::size_t times = 0u;
    for (std::size_t at = out.find("mirrors * "); at != std::string::npos; at = out.find("mirrors * ", at + 1u)) {
        ++times;
    }
    ok &= expect(times == 1u, "rt_reflect_out.hlsl: what the surface mirrors, once");
    const std::string composite = body(apply, "void main(uint3");
    const std::string taken = body(apply, "float3 lit_at(");
    const std::size_t kept = taken.find("[branch] if ((g_pass.w & 2u) != 0u) {"), otherwise = taken.find("} else {"), traced = taken.find("(g_pass.w & 1u) != 0u");
    ok &= expect(kept != std::string::npos && kept < otherwise && otherwise < traced && traced != std::string::npos && !holds(composite, "g_diffuse") && !holds(composite, "g_lamps"),
                 "rt_apply.hlsl: the denoiser's light, or this frame's as traced");
    // The same numbers through: a highlight S of a floor that mirrors a twentieth, and one that mirrors all.
    for (const double mirrors : {0.05, 0.4, 1.0}) {
        const double s = 3.0, r = 0.7, signal = r + s / std::max(mirrors, 1.0e-3);
        ok &= expect(std::abs(mirrors * signal - (mirrors * r + s)) < 1.0e-9, "the reflections by the mirror's share, the highlight as it was");
    }
    return ok;
}

// The checkerboards of Low and Medium (rt_indirect.hlsl, rt_reflect.hlsl): a pixel left out this frame has its four neighbours traced and is
// traced itself the next, whatever row it is in, and half the picture's width of threads reaches every traced pixel once. Planted: the frame
// left out of the pattern, so half the pixels are never traced.
bool a_checkerboard_reaches_every_pixel() {
    bool ok = true;
    for (const char* file : {"rt_indirect_ray.hlsli", "rt_reflect_ray.hlsli"}) {
        const std::string text = shader(file);
        ok &= expect(holds(text, "(g_pass.z & 8u) != 0u"), (std::string(file) + ": the checkerboard's bit").c_str());
    }
    // The lamps' highlights: a pixel left out marks them (a -1).
    ok &= expect(holds(shader("rt_lights.hlsl"), "g_lights_spec[id.xy] = float4(0.0f, 0.0f, 0.0f, -1.0f);"), "a pixel the lamps left out says so, never black");
    const auto whole = [](bool by_frame) {
        constexpr int kWide = 34, kHigh = 7;
        std::vector<int> traced(kWide * kHigh, 0);
        bool right = true;
        for (int frame = 6; frame < 8; ++frame) {
            const auto cast = [&](int x, int y) { return ((x ^ y ^ (by_frame ? frame : 0)) & 1) == 0; };
            std::vector<int> now(kWide * kHigh, 0);
            for (int y = 0; y < kHigh; ++y) {
                for (int thread = 0; thread < kWide / 2; ++thread) {
                    const int x = thread * 2 + ((y ^ (by_frame ? frame : 0)) & 1);
                    right = right && x < kWide && cast(x, y);
                    ++now[static_cast<std::size_t>(y * kWide + x)];
                }
            }
            for (int y = 0; y < kHigh; ++y) {
                for (int x = 0; x < kWide; ++x) {
                    const int n = now[static_cast<std::size_t>(y * kWide + x)];
                    right = right && n == (cast(x, y) ? 1 : 0);
                    right = right && (n == 1 || (x > 0 ? now[static_cast<std::size_t>(y * kWide + x - 1)] == 1 : now[static_cast<std::size_t>(y * kWide + x + 1)] == 1));
                    traced[static_cast<std::size_t>(y * kWide + x)] += n;
                }
            }
        }
        return right && std::all_of(traced.begin(), traced.end(), [](int n) { return n == 1; });
    };
    return ok & expect(whole(true) && !whole(false), "each pixel is traced one frame of two, with traced ones beside it");
}

// No number read from an image or a buffer may set how long a loop runs without a limit of its own: a wrong one hangs the card (12-23, a trial).
bool the_lines_loops_end() {
    const std::string list = shader("rt_lines.hlsli"), tiles = shader("rt_lines.hlsl"), group = shader("rt_line_group.hlsli"), strand = shader("rt_strand.hlsli");
    return expect(holds(list, "line_.count = index < min(g_grid.w, 512u) ? rt_strand_count(words.y) : 0u;") && holds(strand, "return kind_word >> 16u & 0x3FFFu;") &&
                      holds(strand, "if (walk.level <= walk.least) {") && holds(tiles, "own_row = min(walk.level, walk.top);") &&
                      holds(tiles, "const uint many = min(s_found[cut != 0u ? kLineCuts : 0u], kLineMost);") && holds(tiles, "[loop] while (starts != 0u && slot < kLineMost) {") && holds(group, "    many = min(uint2(one.x, other.x), kLineMost);") &&
                      holds(group, "[loop] while (turn.quarter + 1u < kLineQuarters && k - turn.first >= turn.here) {") && holds(group, "min(k - turn.first, kLineThreads - 1u)"),
                  "the glowing lines' passes: every loop has a limit that no image can move");
}

// What the lines lay and what they show are two passes (rt_line_light.hlsl, rt_line_shine.hlsl). As one, the step never came back on Direct3D 12 (NVIDIA 621.47) at
// one picture of a play of Dreadnought, every time, and once in a play of 75 minutes on 12-25: whichever of its two halves was left out, it came back; with every
// loop held to a count, alone on the card, made afresh and on a copy of all it reads, it did not. Neither pass has any of the other's work, and the second asks for a
// highlight's segment only where a line shows one. Planted: the highlights' sum in the first; the light's in the second; the segment asked for with no line.
bool the_lines_light_and_shine_apart() {
    const std::string light = shader("rt_line_light.hlsl"), shine = shader("rt_line_shine.hlsl");
    const auto apart = [](const std::string& lays, const std::string& shows) {
        return holds(lays, "lines_light(on)") && holds(lays, "line_try(on") && !holds(lays, "rt_strand_shine_of(") && !holds(lays, "lines_shine(") && !holds(lays, "line_shaded(") &&
               holds(shows, "lines_shine(on") && holds(shows, "line_shaded(on, wide_line") && !holds(shows, "lines_light(") && !holds(shows, "line_try(") &&
               holds(shows, "[branch] if (wide_line != kLineNone && faces > 0.0f && ");
    };
    std::string guess = shine;
    const std::string guard = "wide_line != kLineNone && ";
    guess.erase(std::min(guess.find(guard), guess.size()), guard.size());
    return expect(apart(light, shine), "rt_line_light.hlsl, rt_line_shine.hlsl: what the lines lay and what they show are worked out apart") &
           expect(!apart(light + "lines_shine(on", shine) && !apart(light, shine + "lines_light(on)") && !apart(light, guess), "either's work in the other, and a segment of no line, are refused");
}

// The tiles' pass (rt_lines.hlsl) reads each picture at one place in it, for all it needs of a pixel; goes to the shared memory once a wave, never once a thread;
// and adds the chances up by the waves' own sums. Planted: a second reading; an atomic of every thread's.
bool the_lines_tiles_are_read_once() {
    const auto once = [](const std::string& text) {
        for (const char* image : {"g_guide.Load(", "g_normals.Load(", "g_material.Load(", "g_base.Load(", "g_item_map.Load("}) {
            const std::size_t at = text.find(image);
            if (at == std::string::npos || text.find(image, at + 1u) != std::string::npos) {
                return false;
            }
        }
        std::size_t atomics = 0u;
        for (std::size_t at = text.find("Interlocked"); at != std::string::npos; at = text.find("Interlocked", at + 1u)) {
            const std::size_t first = text.rfind("WaveIsFirstLane()", at), closed = text.rfind("\n}", at);
            if (first == std::string::npos || at - first > 200u || (closed != std::string::npos && closed > first)) {
                return false;
            }
            ++atomics;
        }
        return atomics == 6u && holds(text, "up_to = WavePrefixSum(mine);") && holds(text, "up_to += WaveActiveSum(before);");
    };
    const std::string tiles = shader("rt_lines.hlsl");
    std::string again = tiles, all = tiles;
    const std::string place = "    const uint quarter = own >> 4u";
    const std::size_t at = std::min(tiles.find(place), tiles.size());
    again.insert(at, "    const float4 first = g_guide.Load(int3(group.xy * 16u, 0));\n");
    all.insert(at, "    InterlockedAdd(s_lines, countbits(reach));\n");
    return expect(once(tiles) && !once(again) && !once(all), "rt_lines.hlsl: each picture read at one place, an atomic a wave");
}

// A pixel's lines are one thread's from its surface to what is written (rt_line_group.hlsli and its two passes): the group waits for its words and for the list of its pixels and never
// again, a pixel's surface is made at one place and lies in no shared memory, and a wave asks for its places in the list at once. Planted: a third wait.
bool a_pixels_lines_are_one_threads() {
    const auto count = [](const std::string& text, const char* what) {
        int many = 0;
        for (std::size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1u)) {
            ++many;
        }
        return many;
    };
    const auto alone = [&](const std::string& text) {
        return count(text, "GroupMemoryBarrierWithGroupSync();") == 2 && count(text, "mirror_surface(") == 1 && count(text, "g_normals.Load(") == 2 && count(text, "g_base.Load(") == 1 &&
               count(text, "groupshared") == 2 && holds(text, "groupshared uint2 s_word[2u * kLineMost], s_patch[kLineQuarters * kLinePatch];") &&
               holds(text, "groupshared uint s_asked[kLineQuarters * kLineThreads], s_many[2];") && count(text, "Interlocked") == 2 && holds(text, "if (WaveIsFirstLane() && (sum.x | sum.y) != 0u) {");
    };
    const std::string light = shader("rt_line_group.hlsli") + shader("rt_line_light.hlsl") + shader("rt_line_shine.hlsl"), last = "    [loop] for (uint k = flat; k < all_; k += kLineThreads) {\n";
    std::string waits = light;
    waits.insert(std::min(waits.find(last), waits.size()), "    GroupMemoryBarrierWithGroupSync();\n");
    return expect(alone(light) && !alone(waits), "rt_line_group.hlsli: a thread has the whole of a pixel, and none waits for another");
}

// A line's highlight is one closed form a lobe and segment (rt_strand_shine.hlsli), and every segment that a patch lists is summed in every frame
// (rt_line_shine.hlsl): no loop over pieces, no arc's angle, no picture read, nothing of a frame before. Planted: a loop; the frame's number in the grid.
bool the_lines_shine_in_closed_form() {
    const auto closed = [](const std::string& text) {
        const std::string sums = body(text, "float rt_lobe_line(") + body(text, "float3 rt_strand_shine_of(");
        return sums.size() > 2000u && sums.find("for (") == std::string::npos && sums.find("while (") == std::string::npos && text.find("atan") == std::string::npos && text.find(".Load(") == std::string::npos &&
               sums.find("pbr_dfg") == std::string::npos;
    };
    const auto whole = [](const std::string& text, const std::string& fit) {
        return holds(text, "rt_strand_shine_of(seen, face.lobes, r / way, line_.r2, line_.reach2)") && holds(text, "rt_strand_walk(line_.first, line_.count, face.mirror, kRtStrandDull, kRtStrandFine)") &&
               !holds(text, "before") && holds(fit, "LineGrid line_grid(int2 pixel, bool thin) {") &&
               body(fit, "LineGrid line_grid(").find("g_more") == std::string::npos;
    };
    const std::string shine = shader("rt_strand_shine.hlsli"), light = shader("rt_line_shine.hlsl"), fit = shader("rt_line_fit.hlsli");
    const auto after = [](std::string text, const std::string& line, const char* more) { return text.insert(std::min(text.find(line), text.size() - line.size()) + line.size(), more); };
    return expect(closed(shine) && !closed(after(shine, "    // g from there on.\n", "    for (uint k = 0u; k < 2u; ++k) {}\n")), "rt_strand_shine.hlsli: a segment's highlight is worked out once a lobe") &
           expect(whole(light, fit) && !whole(light, after(fit, "    LineGrid grid;\n", "    pixel.x += int(g_more.y & 1u);\n")), "rt_line_shine.hlsl: every segment, in every frame, at the same pixels");
}

// The glowing lines at one pixel of four, and on the lamps' checkerboard at one of eight (rt_line_fit.hlsli line_grid, run in rt_emitters_tests.cpp): the pixels
// that are worked out and those that take from them ask the one function, and the checkerboard keeps no pixel for them but the ones it says.
bool the_lines_pixels_take_turns() {
    const std::string list = shader("rt_lines.hlsli"), light = shader("rt_line_group.hlsli"), shine = shader("rt_line_shine.hlsl"), tiles = shader("rt_lines.hlsl"), lamps = shader("rt_lights.hlsl");
    const auto changed = [](std::string text, const std::string& from, const std::string& to) { return text.replace(text.find(from), from.size(), to); };
    // Whose segment a pixel's ray asks for (rt_emitters_tests.cpp test_a_patch_asks_many_segments). Planted: its own patch's; one on any face.
    const auto asks_about = [](const std::string& text) {
        return holds(text, "[branch] if ((four.rates & 3u) == 2u && pick != kLineNone) {\n        pick = line_about(pixel, guide, pick);\n    }") &&
               holds(text, "const int2 from = line_stander(pixel, rt_sample(uint2(pixel), s_lamps_frame, kSampleLightTry | kSampleSecond));") &&
               holds(text, "theirs.g != guide.g || theirs.b != guide.b || dot(rt_unpack_normal(theirs.a), n) < kLineAlike || abs(off) >") &&
               holds(text, "(head.y >> (line_quarter_of(from) * 4u) & 3u) == 2u ? g_line_pick.Load(int3(from, 0)).x : kLineNone");
    };
    // Low has the lines' light on bodies and none of their highlights, neither listed nor worked out (its lights part is 1). Planted: highlights at every level.
    const auto low_is_plain = [&](const std::string& text) {
        return holds(text, "return rt_part(kPartLights) >= 3u && mirror_lit(") && holds(text, "return line_mirrors(material) && !mirror_wide(material.r, item);") &&
               holds(tiles, "const bool shines = line_mirrors(material);") && holds(shine, "wide = line_mirrors(material) && material.r >= kHalfRough, fine = (asked & kLineAskSharp) != 0u && line_sharp(material, item);");
    };
    std::string planted = list;
    const std::size_t at = planted.find("rt_part(kPartLights) >= 3u && ");
    return expect(low_is_plain(list) && !low_is_plain(planted.erase(std::min(at, planted.size()), 30u)), "rt_lines.hlsli: Low's lines light bodies alone") &
           expect(holds(list, "four.grid = line_grid(pixel, g_pass.y != 0u);") && holds(list, "return rate == 0u || all(four.grid.part == 0.0f) || all_ < kLineEnough;") && holds(list, "from[k] = line_from(four.grid, k);") &&
                      holds(light, "const LineGrid grid = line_grid(pixel, g_pass.y != 0u);") && holds(light, "if (even && line_beside(grid, pixel) >= kLineEnough) {") &&
                      holds(light, "if (guide.a != 0.0f && !lamps_left_out(pixel, g_guide, size, guide)) {"),
                  "rt_lines.hlsli, rt_line_group.hlsli: one grid says which pixels the lines are worked out at") &
           expect(asks_about(lamps) && !asks_about(changed(lamps, "        pick = line_about(pixel, guide, pick);\n", "")) && !asks_about(changed(lamps, "dot(rt_unpack_normal(theirs.a), n) < kLineAlike", "false")),
                  "rt_lights.hlsl: where four pixels stand for a patch each asks for a segment of one about it, on its own face");
}

// A moving body's image in a mirror goes by that body's own move (rt_reflect.hlsl ReflectHitInfo).
bool a_reflections_history_goes_with_its_image() {
    const std::string mirror = shader("rt_reflect.hlsl");
    // How a moving body faced then is read between its pixels from the whole normals, planted as the nearest pixel's packed one: a rocking hull's
    // mirror image came apart in rings.
    const auto whole = [](const std::string& text) { return holds(text, "rt_faced_then(g_guide_before, g_normals_before, centre + motion.xy, size, guide, motion.z, "); };
    std::string packed = mirror;
    packed.replace(packed.find("rt_faced_then("), 14u, "rt_unpack_normal(");
    const bool ok = expect(whole(mirror) && !whole(packed), "the way a moving body faced a frame ago is read between its pixels, whole");
    return ok & expect(holds(mirror, "rt_mirrored(") && holds(mirror, "kItemDynamic") && holds(mirror, "rr_mirror_share("), "rt_reflect.hlsl: a moving body's image by its own move");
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

// Painted light taken out of a surface stands in its corners' gains, which the cook writes only where the record holds
// the paint they take out (pbr_pack.rs held_stops). Applied only where the record read a vertex colour, the light painted
// into a surface's picture stayed in it: urchin eyes, bees, larvae at half their colour and less.
bool every_surfaces_corner_gains_are_applied() {
    const std::string paint = body(shader("rt_shade.hlsli"), "RtPaint rt_paint_at(");
    return expect(holds(paint, "pbr_art(m.art, pbr_art_texel(m.detail, art.rgb), face.vertex)) * face.clean;"),
                  "rt_shade.hlsli rt_paint_at: the corners' gains are applied to every surface");
}

// A record's pictures are read by the mesh's coordinate that the record names (item word 22), in every pass alike, and light the game lays
// by the place in the world is read by the draw's own rows and nowhere by the mesh's coordinate (rt_map_places.h, place_light.rs).
bool a_record_is_read_by_its_own_coordinate() {
    bool ok = true;
    const std::string shade = shader("rt_shade.hlsli"), corners = body(shade, "RtCorners rt_corners(");
    ok &= expect(holds(corners, "const uint uv_at = later != 0u ? base + (later & 0x0FFFFFFFu) * 4u + n * ((later >> 28u) * 4u) : head_at + 16u;") &&
                     holds(shade, "v.uv = asfloat(b.Load2(uv_at));"),
                 "rt_shade.hlsli rt_corners: a corner's coordinate is the one the item's word 22 names");
    // Every reader of a triangle's corners gives the word, but the one that takes no coordinate from them.
    for (const char* file : {"rt_shade.hlsli", "rt_surface.hlsl", "rt_apply.hlsl", "rt_reflect.hlsl", "rt_rr_guides.hlsl"}) {
        const std::string text = shader(file);
        for (std::size_t at = text.find("rt_corners(w0"); at != std::string::npos; at = text.find("rt_corners(w0", at + 1u)) {
            const std::string call = text.substr(at, text.find(';', at) - at);
            ok &= expect(holds(call, "+ 88u)") || holds(call, "g_items.Load(at + 40u), 0u, 0u, triangle_)"), (std::string(file) + ": " + call).c_str());
        }
    }
    const std::string paint = body(shade, "RtPaint rt_paint_at("), light = body(shade, "float3 rt_place_light("), hit = body(shade, "void rt_hit_read(");
    ok &= expect(holds(paint, "rt_map(placed ? kPbrNoTexture : m.maps.w, uv,") && holds(paint, "p.emission = placed ? float3(0.0f, 0.0f, 0.0f) : p.emission;"),
                 "rt_shade.hlsli rt_paint_at: a light by the place is not laid by the mesh's coordinate, nor whole");
    ok &= expect(holds(light, "rt_wave_world(place)") && holds(light, "& kCoordPlace) != 0u"), "rt_shade.hlsli rt_place_light: by the world's place, where the draw gave rows");
    ok &= expect(holds(hit, "[branch] if (rt_lit_by_place(m)) {\n            h.emission += rt_place_light(at, m, h.at,"), "rt_shade.hlsli rt_hit_read: every ray that meets it sees it");
    // Both ends of the block and of the code: the words the renderer writes are the bytes the shader reads.
    std::istringstream in = source_file(g_root + "/runtime/src/render/core/rt_glue.cpp");
    std::ostringstream glue;
    glue << in.rdbuf();
    ok &= expect(holds(glue.str(), "kRtEnvironmentWords = 56u;") && holds(glue.str(), "kRtCoordPlace = 64u;") && holds(glue.str(), "std::memcpy(&block[48], place, sizeof(place));") &&
                     holds(light, "block + 192u") && holds(light, "block + 208u") && constant(shade, "kMapByPlace") == 7.0 && holds(shade, "kCoordPlace = 64u;"),
                 "rt_glue.cpp and rt_shade.hlsli: one place for the rows of a light by the place");
    ok &= expect(holds(glue.str(), "core::rt_colour_read_by(worn, look.base_coord, second, cut.cutout)") &&
                     holds(glue.str(), "rt_coordinates(list, item, colour_map, colour_by,") && holds(glue.str(), "coordinate_rows(sources, constants.vertex_rows, rows, base - 1u, 2u,"),
                 "rt_glue.cpp: a colour map is moved by the coordinate its record says");
    return ok;
}

// A bed under water is shaded by a normal that leans toward the surface (bed_leaned): put in the hit only once the radiance cache and
// the lamps' rays have gone by the bed's own. As it was, bed_light turned the hit's normal itself, before both.
bool a_beds_rays_leave_by_its_own_normal() {
    const std::string text = shader("rt_transmit.hlsl"), lean_ = "last.l.h.ns = bed_leaned(last.l.h.ns, up);";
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

// A shadow ray's start over a round thing's flat facet (rt_offset.hlsli lift_toward): the shader's part of the lift is the host's
// (rt_offset.h), which rt_geometry_tests holds to a leg that stands on its own plank, and the sun's, the lamps' and a hit's ray all take it.
// With the whole lift for every ray, Mario threw no shadow on what he stood on.
bool a_shadow_rays_start_is_the_hosts() {
    const std::string offset = shader("rt_offset.hlsli"), common = shader("rt_common.hlsli"), lamps = shader("rt_lights.hlsl"), shade = shader("rt_shade.hlsli");
    const std::string own = body(offset, "float lift_toward(float lift, float facing, float away)");
    bool ok = expect(holds(offset, "kLiftNone = 0.25f, kLiftLeast = 2.0f, kLiftFar = 1.0f / 1024.0f;") && galaxy::render::rt::kLiftNone == 0.25f &&
                         galaxy::render::rt::kLiftLeast == 2.0f && galaxy::render::rt::kLiftFar == 1.0f / 1024.0f,
                     "rt_offset.hlsli, rt_offset.h: one set of numbers for the lift");
    ok &= expect(holds(own, "const float least = min(lift, kLiftLeast + away * kLiftFar);") &&
                     holds(own, "return lerp(lift, least, smoothstep(0.0f, kLiftNone, facing));") && own.find("return") == own.rfind("return"),
                 "rt_offset.hlsli lift_toward: the host's rule, and no other way out");
    ok &= expect(holds(common, "lift_toward(s.lift, dot(s.normal, way), s.away)") && holds(lamps, "lift_toward(g_lamp_facet.w, facing, length(facet))") &&
                     holds(shade, "lift_toward(s.lift, dot(dir, s.normal), s.away)") && holds(shade, "lift_toward(h.lift, dot(h.ng, sun), length(h.at))"),
                 "the sun's ray, a lamp's, a bounce's and a hit's take the part their way needs");
    return ok;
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
    const std::string sun = shader("rt_sun.hlsl");
    bool ok = expect(holds(sun, "if (!layer_two) {\n                    v.w = kSunUnasked;") && holds(shader("rt_frame.hlsli"), "kSunUnasked = -1.0f;"), "rt_sun.hlsl: a turned face is told apart");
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

// Ultra's second ray goes where the pixel's history finds rays that part; without a history, where the group's first answers do. Planted: at every pixel without a
// history, which was two rays for a stage of open sun.
bool the_suns_second_ray_goes_where_rays_part() {
    const std::string sun = shader("rt_sun.hlsl");
    const auto parts = [](const std::string& text) {
        return holds(text, "second = was >= 0.0f && rt_part_ultra(kPartSun) && rt_toss_twice(was);") &&
               holds(text, "if (was < 0.0f && own && rt_part_ultra(kPartSun) && float(s_most - min(s_least, s_most)) > 255.0f * kSunAlike) {");
    };
    std::string both = sun;
    both.replace(both.find("second = was >= 0.0f && "), 24u, "second = ");
    bool ok = expect(parts(sun) && !parts(both), "rt_sun.hlsl: the second ray where the first ones part");
    ok &= expect(holds(sun, "int2(floor(float2(px) + motion.xy + 0.5f))") && holds(sun, "rt_same_surface_before(guide, g_guide_before.Load(int3(from, 0)), motion.z)"), "its history is its own surface's, where it stood");
    return ok && expect(holds(sun, "if (g_pass.w == 0u || !rt_history()) {"), "without one every pixel traces its own ray");
}

// The sun's rays in a group's list (rt_sun.hlsl main): taken in two turns, every ray traced once. The planted fault: the second turn
// begins at the list's first ray again.
bool a_groups_rays_are_each_traced_once() {
    const std::string sun = shader("rt_sun.hlsl");
    bool ok = expect(holds(sun, "for (uint e = begun + flat; e < rays; e += kGroupThreads) {") && holds(sun, "begun = rays;") &&
                         holds(sun, "s_rays[at + 1u] = flat | kRaySecond;") && holds(sun, "s_seen[flat | kRaySecond]") && constant(sun, "kGroupSide") == 16.0 &&
                         holds(sun, "s_rays[2u * kGroupThreads];"),
                     "rt_sun.hlsl: the group's list is traced whole, turn after turn");
    constexpr std::size_t kThreads = 256u;
    const auto once = [](std::size_t first, std::size_t both, bool goes_on) {
        std::vector<unsigned> traced(both, 0u);
        std::size_t begun = 0u;
        for (const std::size_t rays : {first, both}) {
            for (std::size_t thread = 0u; thread < kThreads; ++thread) {
                for (std::size_t e = begun + thread; e < rays; e += kThreads) {
                    ++traced[e];
                }
            }
            begun = goes_on ? rays : 0u;
        }
        return std::all_of(traced.begin(), traced.end(), [](unsigned n) { return n == 1u; });
    };
    ok &= expect(once(128u, 128u, true) && once(128u, 256u, true) && once(300u, 511u, true) && once(0u, 512u, true), "every ray once, however many each turn adds");
    return ok && expect(!once(128u, 256u, false), "planted: begun again, the first turn's rays are traced twice");
}

// A pixel takes its neighbours' sun only where all of them agree and its own history holds the same (rt_sun.hlsl sun_beside, kSunHeld): over a
// line of shadow a pixel wide and in a half shade every pixel traces its own ray, in the open sun half of them. The planted fault: without the
// history a line's pixels take the sun beside them.
bool the_suns_answer_is_shared_where_it_is_one() {
    const std::string sun = shader("rt_sun.hlsl");
    const double alike = constant(sun, "kSunAlike"), held = constant(sun, "kSunHeld");
    bool ok = expect(holds(sun, "alike = alike && s_first[other] == item;") && holds(sun, "return alike && all(most.rgb - least.rgb <= kSunAlike);") &&
                         holds(sun, "own = !sun_beside(flat, item + 1u, taken) || (!layer_two && abs(sun_mean(taken.rgb) - was) > kSunHeld);"),
                     "rt_sun.hlsl: the rule");
    std::uint32_t seed = 7u;
    const auto taken = [&](double (*history)(int, int), bool asks_history) {
        std::vector<double> ray(256u);
        for (int p = 0; p < 256; ++p) {
            seed = seed * 1664525u + 1013904223u;
            ray[static_cast<std::size_t>(p)] = static_cast<double>(seed >> 8u) / 16777216.0 < history(p & 15, p >> 4) ? 1.0 : 0.0;
        }
        int count = 0;
        for (int y = 1; y < 15; ++y) {
            for (int x = 1 + (y & 1); x < 15; x += 2) {
                const double beside[] = {ray[y * 16 + x - 1], ray[y * 16 + x + 1], ray[(y - 1) * 16 + x], ray[(y + 1) * 16 + x]};
                const auto [least, most] = std::minmax_element(std::begin(beside), std::end(beside));
                count += *most - *least <= alike && (!asks_history || std::fabs(*most - history(x, y)) <= held) ? 1 : 0;
            }
        }
        return count;
    };
    const auto open_sun = [](int, int) { return 1.0; };
    const auto half_shade = [](int, int) { return 0.5; };
    const auto line = [](int x, int y) { return x + y == 15 ? 0.0 : 1.0; };  // on the pixels that ask last, the lit ones beside it asked first
    ok &= expect(taken(open_sun, true) == 98, "in the open sun every second pixel takes its neighbours' answer");
    ok &= expect(taken(half_shade, true) == 0, "in a half shade every pixel traces its own");
    const int beside_line = taken(line, true);
    return ok && expect(taken(line, false) > beside_line, "planted: without its history a line one pixel wide is lost to the light beside it");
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
    for (const char* const name : {"rt_reflect_ray.hlsli", "rt_reference.hlsl", "rt_reference_paths.hlsli"}) {
        const std::string text = shader(name);
        ok &= expect(holds(text, "rt_ggx_way") && !holds(text, "rt_ggx_reflect("), (std::string(name) + ": the lobe's way is rt_ggx_way's").c_str());
    }
    // By its caller's two numbers alone: no white one, no way but the lobe's. The planted fault: the mirror's own way where a draw is lost.
    const std::string drawn = shader("rt_sampling.hlsli");
    const auto even = [](const std::string& text) {
        const std::string all_ = body(text, "float3 rt_ggx_drawn(") + body(text, "float3 rt_ggx_way(");
        return holds(all_, "rt_ggx_from_cap(") && !holds(all_, "rt_random") && !holds(all_, "reflect(");
    };
    const std::string ends = "    return rt_ggx_from_cap(n, v, alpha, bound, float2(view";
    std::string planted = drawn;
    const std::size_t at = planted.find(ends);
    ok &= expect(at != std::string::npos, "rt_sampling.hlsli: where the lobe's way ends");
    planted.insert(at == std::string::npos ? 0u : at, "    return reflect(-v, n);\n");
    ok &= expect(even(drawn) && !even(planted),
                 "rt_sampling.hlsli: a way of the lobe takes its two numbers and no white one, and is never the mirror's own");
    return ok;
}

// Rays apart from what they meet (rt_hit_record.hlsli): the pass that casts them reads no hit and lights nothing, the pass that lights them casts none of
// them again, and both make the ray by one function. Planted: the light worked out where the ray is cast; the first way of the look cast twice; a ray
// left out of the record, whose texel would hold what an older frame left there; the shading pass at its own thread's pixel, which the order gave another; the
// bounce's record at the pixel in one pass and at the thread in the other; Low's sky light with a hit's reading in it.
bool rays_are_cast_apart_from_their_light() {
    const std::string cast = shader("rt_reflect_trace.hlsl"), lit = shader("rt_reflect.hlsl"), shade = shader("rt_shade.hlsli"), order = shader("rt_hit_order.hlsl");
    const auto count = [](const std::string& text, const std::string& what) {
        std::size_t n = 0u;
        for (std::size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1u)) {
            ++n;
        }
        return n;
    };
    const auto changed = [](std::string text, const std::string& what, const char* to) {
        const std::size_t at = text.find(what);
        return at == std::string::npos ? std::string() : text.replace(at, what.size(), to);
    };
    const auto casts = [&](const std::string& text) {
        return count(text, "mirror_ray(") == 1u && count(text, "rt_closest(") == 1u && !holds(text, "rt_hit_read(") &&
               !holds(text, "rt_hit_radiance") && !holds(text, "rt_look(") && count(text, "g_hits[") == 2u && holds(text, "g_hits[at] = rt_hit_pack(hit);") &&
               holds(text, "g_hits[other] = rt_hit_pack(rt_ray_none(none ? kRayNone : kRayLeftOut));");
    };
    const auto takes = [&](const std::string& text) {
        const std::size_t given = text.find("#define RT_LOOK_GIVEN 1"), read = text.find("#include \"rt_shade.hlsli\"");
        return given != std::string::npos && given < read && count(text, "mirror_ray(") == 1u && count(text, "rt_look(") == 1u && holds(text, "g_look_first = hit;") &&
               holds(text, "const uint2 px = order_ray(thread.xy, g_order.Load(int3(thread.xy, 0)));") && holds(text, "rt_hit_unpack(g_hits.Load(int3(px, 0)))");
    };
    const auto first = [](const std::string& text) {
        return holds(text, "[branch] if (leg == 0u) {\n                met = g_look_first.kind == kRayThing;");
    };
    const auto sorts = [](const std::string& text) {
        return holds(text, "g_order[corner + order_thread(turn, across)] = order_pack(order_thread(k, across));") && holds(text, "if (at.x < width && at.y < height) {") &&
               holds(text, "InterlockedAdd(g_next[g_buckets[k]], 1u, turn);");
    };
    const std::string sent = shader("rt_indirect_trace.hlsl"), bounced = shader("rt_indirect.hlsl"), sky = shader("rt_indirect_sky.hlsl");
    const auto sends = [&](const std::string& text) {
        return count(text, "gi_ray(") == 1u && count(text, "rt_gather(") == 1u && !holds(text, "rt_hit_read(") && !holds(text, "rt_hit_radiance") && count(text, "g_hits[") == 1u &&
               holds(text, "pixel = gi_pixel(thread.xy, 0u);") && holds(text, "\n    g_hits[thread.xy] = rt_hit_pack(hit);\n}");
    };
    const auto lights = [&](const std::string& text) {
        return count(text, "gi_ray(") == 1u && !holds(text, "rt_gather(") && holds(text, "const uint2 ray = order_ray(thread.xy, g_order.Load(int3(thread.xy, 0)));") &&
               holds(text, "const int2 pixel = gi_pixel(ray, 0u);") && holds(text, "indirect_at(pixel, size, rt_hit_unpack(g_hits.Load(int3(ray, 0))));") &&
               holds(text, "const int2 other = gi_pixel(ray, k);");
    };
    const auto counts = [&](const std::string& text) {
        return count(text, "rt_closest(") == 1u && holds(text, "gi_ray(pixel, size, false)") && !holds(text, "rt_hit_read(") && !holds(text, "rt_hit_radiance") &&
               holds(text, "g_raw[uint2(other)] = float4(0.0f, 0.0f, 0.0f, -1.0f);") && holds(text, "min(far_, kNoOccluder)) : float4(rt_sky_mean(), kNoOccluder);");
    };
    return expect(sends(sent) && !sends(changed(sent, "g_hits[thread.xy]", "g_hits[uint2(pixel)]")), "rt_indirect_trace.hlsl: one ray a thread, and a record for each") &
           expect(lights(bounced) && !lights(changed(bounced, "g_hits.Load(int3(ray, 0))", "g_hits.Load(int3(pixel, 0))")) && !lights(bounced + "rt_gather("),
                  "rt_indirect.hlsl: what it lights was found before it, in the order it was put in") &
           expect(counts(sky) && !counts(sky + "rt_hit_read("), "rt_indirect_sky.hlsl: the open sky counted, nothing read") &
           expect(casts(cast) && !casts(cast + "rt_hit_radiance(") && !casts(changed(cast, "g_hits[other] = rt_hit_pack(rt_ray_none(none ? kRayNone : kRayLeftOut));", ";")),
                  "rt_reflect_trace.hlsl: one ray a pixel, and a record for each") &
           expect(takes(lit) && !takes(changed(lit, "#define RT_LOOK_GIVEN 1", "")) && !takes(changed(lit, "order_ray(thread.xy, g_order.Load(int3(thread.xy, 0)))", "thread.xy")),
                  "rt_reflect.hlsl: what it lights was found before it, in the order it was put in") &
           expect(first(shade) && !first(changed(shade, "[branch] if (leg == 0u) {\n                met = g_look_first", "[branch] if (false) {\n                met = g_look_first")),
                  "rt_shade.hlsli: a look whose first way is known casts it no more") &
           expect(sorts(order) && !sorts(changed(order, "if (at.x < width && at.y < height) {", "{")), "rt_hit_order.hlsl: each ray has its turn, and no place past the picture is read");
}

// Ultra's two sun rays (rt_sun.hlsl): their V's mean and the nearer of the two distances, a blended thing's as a solid's, the
// same whichever of the two was drawn first; a miss (kNoOccluder, past every distance) never hides the other's.
// What a solid lets by is `share`: none, or a flower bed's petals' (through_sheets), which rests on the caster and keeps its distance.
bool two_sun_rays_are_one_whichever_is_first() {
    const std::string text = shader("rt_sun.hlsl");
    bool ok = expect(holds(text, "float4 v = float4(1.0f, 1.0f, 1.0f, kNoOccluder);\n    const float2 u") &&
                         holds(text, "v = float4(share, share, share, min(occluder + clear, kFarthestOccluder));") &&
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
// factor on the sun's V, which the body and the specular picture take, none on the sky's mirror.
bool a_reliefs_shadow_is_on_its_highlight() {
    const std::string apply = shader("rt_apply.hlsl"), mirror = shader("rt_reflect_out.hlsl");
    return expect(holds(shader("rt_surface.hlsl"), "float((class_ & 15u) | flags) / 255.0f, 1.0f - relief_shade);") &&
                      holds(apply, "reached * (1.0f - material.a)") && holds(mirror, ": rt_untraced_v(about)) * (1.0f - material.a);") && holds(mirror, "mirrors * seen + broad, about) + sharp"),
                  "rt_apply.hlsl: the relief's own shadow is on the sun's light once, and on no mirrored sky");
}

// A pool's pixel with white water over a share `p` of it (rt_clear.hlsl): p of the froth and 1 - p of the liquid, whose mirror
// F takes from the liquid alone. Under even light every split of it sums to 1 with a white froth; a fall keeps its own rule.
bool a_pools_froth_is_beside_its_mirror() {
    const std::string text = shader("rt_clear.hlsl");
    bool ok = expect(holds(text, "const float3 froth = (kPlungeAlbedo * plunge_waves * (1.0f - froth_sheet) + min(rt_lin(froth_layer.rgb), 0.9f) * froth_sheet) * (sun * v + sky);") &&
                         holds(text, "foam ? float3(1.0f, 1.0f, 1.0f) : 1.0f - plunge - mirror_rgb;") &&
                         holds(text, "const float3 below = keep_rgb * under * film_dye + froth;") && holds(text, "film_dye = float3(1.0f, 1.0f, 1.0f);") && !holds(text, "under = lerp(under, kPlungeAlbedo"),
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

// The sea as a shallow to the light: a beam's and a picture's absorption counts a longest way (the game's seas are
// toys tens of metres deep), while the deep water's own colour takes the whole way, or it would vanish.
bool the_seas_light_counts_a_shallows_way() {
    const std::string text = shader("rt_common.hlsli");
    bool ok = expect(holds(text, "static const float kWaterLongestWay = 1500.0f;") &&
                         holds(text, "return rt_water_taken(min(way, kWaterLongestWay) * (rt_eye_under() ? kUnderUsed : 1.0f));") &&
                         holds(text, "static const float kWaterLongestLook = 20000.0f;") &&
                         holds(text, "const float held = rt_eye_under() ? min(way, kWaterLongestLook) : way;") &&
                         holds(text, "const float3 whole = rt_water_taken(way) * exp(-way / (rt_water_clear() * rt_water_particle_ways()));"),
                     "rt_common.hlsli: the absorption holds its way, the cover takes the whole of it");
    // Beach Bowl's clear way (4000 x 7) and the sea's ratios: a bed's sun keeps over 7/10 of its red and 9/10 of green.
    const double clear = 28000.0, held = 1500.0;
    ok &= expect(std::exp(-held / clear * 0.340 / 0.0565) > 0.7 && std::exp(-held / clear) > 0.9,
                 "a bed far under the game's surface keeps its colour");
    // The far look: red all but gone, green and blue kept by about half (a light cyan, not navy).
    const double look = 20000.0;
    ok &= expect(std::exp(-look / clear * 0.340 / 0.0565) < 0.05 && std::exp(-look / clear) > 0.4,
                 "the far water under Beach Bowl's sea is a light cyan");
    return ok;
}

// The water seen from under it is hidden behind what is drawn in front of it (Bonefin's far side past its core).
bool water_from_under_is_hidden_behind_the_drawn() {
    const std::string text = shader("rt_transmit.hlsl");
    return expect(holds(text, "if (dot(before_it, before_it) > 0.0f && -u.at.z > -before_it.z + max(kClearSlack * -before_it.z, 1.0f) * 1.001f) {"),
                  "rt_transmit.hlsl: the surface from below is hidden behind what is drawn");
}

// A look off the water's underside keeps to its side of the still surface (rt_transmit.hlsl level_kept) and meets no other wave of the surface
// it has left (rt_shade.hlsli rt_water_candidate), so it ends in the bed, the far water or the sky. By the distance from where it left, the
// planted fault, a look along under Beach Bowl's sea met the next wave's hollow, was turned back whole there and gave the near water's own dark
// colour: flat dark patches as wide as the wave, moving with it. The far side of a ball of water (Bonefin) is another surface and is met.
bool a_look_off_the_waters_underside_meets_no_other_wave() {
    const std::string transmit = shader("rt_transmit.hlsl"), shade = shader("rt_shade.hlsli");
    bool ok = expect(holds(body(transmit, "float3 level_kept(float3 dir, float3 level)"), "return down < 0.0f ? dir - (2.0f * down) * level : dir;") &&
                         holds(transmit, "const float3 mirror_dir = level_kept(reflect(eye_dir, mirror_face), level);") && holds(transmit, "un) : -un, -level);") &&
                         holds(transmit, "g_water_left_level = level;\n            g_water_left_gap = kClearSheetGap + ring_swing(rt_item_ring(at));"),
                     "rt_transmit.hlsl: both looks off the underside keep to their side of the still surface");
    ok &= expect(holds(body(transmit, "float3 water_down("), "return ring != 0u ? -rt_ring_normal(ring, place) :"),
                 "rt_transmit.hlsl: down into the water is by the body, not by the look");
    ok &= expect(holds(body(shade, "bool rt_water_candidate("),
                       "(!left || abs(dot(origin + dir * at_t - g_water_left_at, g_water_left_level)) >= g_water_left_gap)"),
                 "rt_shade.hlsli: a face of the surface left is known by its height, not by its distance");
    const double gap = constant(shader("rt_shade.hlsli") + shader("rt_common.hlsli"), "kClearSheetGap");
    ok &= expect(gap > 48.0 && gap < 200.0, "kClearSheetGap stands over a sea's swell from hollow to crest");
    ok &= expect(holds(body(shader("rt_sea.hlsli"), "float ring_swing(uint ring)"),
                       "return b.kind == kSeaRing ? 2.0f * abs(b.rate) * (abs(b.swell.z) + abs(b.swell.w)) : 0.0f;"),
                 "rt_sea.hlsli: a ring's water swings by both its waves, hollow to crest");
    // The looks of an eye `deep` under a sea that lies at y = 0, a little up: how many meet it, and how many of those another wave turns back,
    // by its height over the level (`wide` the gap) and, planted, by its distance and the look's own way.
    int seen = 0, dark_now = 0, dark_planted = 0;
    const auto look_up = [&](const auto& sea, double first, double last, double wide) {
        seen = dark_now = dark_planted = 0;
        for (double deep = first; deep <= last; deep += (last - first) / 5.0) {
            for (double rise = 0.01; rise < 0.35; rise += 0.007) {
                double x = 0.0, y = -deep;
                const double cx = std::cos(rise), cy = std::sin(rise);
                while (y < sea(x) && x < 60000.0) {
                    x += 0.5 * cx, y += 0.5 * cy;
                }
                if (x >= 60000.0) {
                    continue;
                }
                ++seen;
                const double slope = (sea(x + 0.5) - sea(x - 0.5)), len = std::sqrt(1.0 + slope * slope);
                const double nx = slope / len, ny = -1.0 / len, along = cx * nx + cy * ny;  // the face, down into the water
                const double rx = cx - 2.0 * along * nx, ry = cy - 2.0 * along * ny;
                const auto turned_back = [&](bool planted) {
                    const double dy = planted ? ry : ry > 0.0 ? -ry : ry;
                    const double x0 = x, y0 = y;
                    bool under = true;
                    for (double t = 1.0; t < 20000.0; t += 1.0) {
                        const double px = x0 + rx * t, py = y0 - 0.5 + dy * t;
                        const bool still_under = py < sea(px);
                        if (under && !still_under && (planted ? std::hypot(px - x0, py - y0) : std::abs(py - y0)) >= wide) {
                            return true;
                        }
                        under = still_under;
                    }
                    return false;
                };
                dark_now += turned_back(false) ? 1 : 0;
                dark_planted += turned_back(true) ? 1 : 0;
            }
        }
    };
    // A swell 12 high and 900 long, the wind's waves 3 high on it.
    look_up([](double x) { return 12.0 * std::sin(x * 6.2831853 / 900.0) + 3.0 * std::sin(x * 6.2831853 / 140.0 + 1.0); }, 20.0, 60.0, gap);
    ok &= expect(seen > 100 && dark_now == 0, "no look off the underside is turned back by another wave of the same sea");
    ok &= expect(dark_planted * 40 > seen, "planted: by the distance and its own way some of them are (16 of 294), the dark patches");
    // A ring's water: Sea Slide's two waves, 80 and 100 high (OceanRing::calcWaveHeight), the wind's on them; the eye 10 to 110 under its face.
    const auto ring = [](double x) { return 80.0 * std::sin(0.0003 * x + 0.7) + 100.0 * std::sin(0.0025 * x) + 3.0 * std::sin(x * 6.2831853 / 140.0 + 1.0); };
    look_up(ring, -44.0, 56.0, gap + 2.0 * (80.0 + 100.0));
    const int ring_seen = seen, ring_now = dark_now;
    look_up(ring, -44.0, 56.0, gap);
    std::printf("off the underside of a ring's water: %d looks, %d turned back by the next wave, %d by the gap of a sea's swell alone\n", ring_seen, ring_now, dark_now);
    ok &= expect(ring_seen > 100 && ring_now == 0, "nor by another wave of the same ring");
    ok &= expect(dark_now * 40 > ring_seen, "planted: by the gap of a sea's swell alone some of them are, Sea Slide's dark patches");
    // A ball of water 1500 across: straight through it, the far side is 3000 under the level it left.
    ok &= expect(2.0 * 1500.0 >= gap, "the far side of a ball of water is another surface");
    return ok;
}

// A look its underside turns back into a ball of water ends at the ball's far side, however low it goes along under the face. The far side of a low
// one lies within the gap of the level it left and is no water it can meet: without an end of its own, the planted fault, it went on past the ball
// and took the light of endless water. Just under the face of Bonefin's ball bright areas with a hard edge stood beside the dark ones.
bool a_look_back_into_a_ball_of_water_ends_at_its_far_side() {
    const std::string transmit = shader("rt_transmit.hlsl"), sea = shader("rt_sea.hlsli");
    const auto ends = [](const std::string& text) {
        return holds(text, "const float ball_way = out_ ? 0.0f : water_ball_way(rt_item_ring(at), u.at, under_dir);") &&
               holds(text, "const bool low = ball_way > 0.0f && ball_way * dot(under_dir, level) < 2.0f * g_water_left_gap;") &&
               holds(text, "under_dir, low ? max(ball_way, 1.0f) : kSeenReach, under_cone, low, low);") &&
               holds(text, "const float far_ = k.met ? k.far_ : ball_way > 0.0f ? ball_way : 1e30f;") && holds(text, "under_fill(far_, under_sun.xxx)") &&
               holds(text, "const float sight = rt_under_sight(far_);");
    };
    bool ok = expect(ends(transmit), "rt_transmit.hlsl: a look back into a ball of water ends at its far side");
    ok &= expect(holds(body(sea, "bool water_ball("), "return kind == 2u || kind == 5u || kind == 10u;") &&
                     holds(body(sea, "float water_ball_way("), "max(-2.0f * dot(dir, at - asfloat(g_items.Load3(row))), 0.0f) : 0.0f;"),
                 "rt_sea.hlsli: its far side by the still ball, for the bodies that are balls");
    std::string planted = transmit;
    constexpr const char* rule = "ball_way > 0.0f ? ball_way : 1e30f;";
    if (const std::size_t at = planted.find(rule); at != std::string::npos) {
        planted.replace(at, std::strlen(rule), "1e30f;");
    }
    ok &= expect(!ends(planted), "planted: a look with no end is refused");
    // Bonefin's ball, 4600 to its face and seen into 2200 units: looks up at the face from 5 to 60 units under it, a twentieth of a degree apart. The
    // light the water sends on the way back under the face is 1 - its sight (rt_common.hlsli rt_under_sight): from look to look it changes little,
    // whatever wave stands at the far side (`wave`, off the still face), where an island past the ball takes a look that goes on.
    const std::string shade = shader("rt_common.hlsli") + shader("rt_shade.hlsli");
    const double radius = 4600.0, gap = constant(shade, "kClearSheetGap"), sight = constant(shade, "kUnderSight") * 2200.0;
    const auto light = [&](double way) { return 1.0 - std::exp(-std::pow(way / sight, 1.6)); };
    const auto jump = [&](double low) {  // a look ends at the still ball's far side where that lies within `low` gaps of the level it left
        double most = 0.0;
        for (const double wave : {-20.0, 0.0, 20.0}) {
            for (double deep = 5.0; deep <= 60.0; deep += 5.0) {
                double before = -1.0;
                for (double rise = 0.0; rise < 0.35; rise += 0.0009) {
                    const double sine = std::sqrt(1.0 - std::pow((radius - deep) / radius * std::cos(rise), 2.0));  // how steep it meets the face from under it
                    const double way = 2.0 * radius * sine, under = way * sine;
                    const double now = under + wave >= gap || under < low * gap ? light(way) : 1.0;
                    most = before < 0.0 ? most : std::max(most, std::abs(now - before));
                    before = now;
                }
            }
        }
        return most;
    };
    const double now = jump(2.0), by_the_gap = jump(1.0), endless = jump(0.0);
    std::printf("back into a ball of water: from look to look its light changes %.3f at most; to the gap alone %.3f, without its far side %.3f\n", now, by_the_gap, endless);
    ok &= expect(now < 0.02, "the light changes evenly");
    return ok & expect(by_the_gap > 0.05 && endless > 0.1, "planted: by the gap alone a wave leaves a bright sliver; without a far side it jumps");
}

// Water the stage's own model draws has no ring (Deep Dark: one level sheet over pools at four heights): the camera goes through it by halves as
// through a sea, each look from the lens on and by the sheet as it is drawn.
bool the_camera_goes_through_a_drawn_sheet_by_halves() {
    const std::string vis = shader("rt_primary_vis.hlsl"), sea = shader("rt_water_vis.hlsli");
    bool ok = expect(holds(vis, "[branch] if (named && g_pass.x == 1u && rt_eye_sheet() && (g_items.Load(g_at.x + item * kItemBytes + 44u) & 255u) == kClassWater) {\n"
                                "        named = water_vis_drawn_t(centre, item, primitive) >= kEyeLens;"),
                     "rt_primary_vis.hlsl: a sheet before the lens is behind the look");
    ok &= expect(holds(body(sea, "float water_sheet_over("), "TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE, kMaskWater, ray);") &&
                     holds(body(sea, "bool water_sheet_begins_under("),
                           "return (sheet_over < kNoSheet ? sheet_over + kEyeLens * dot(g_eye_sea.xyz, rt_eye_ray(g_ray, centre)) : g_eye_sea.w) < 0.0f;"),
                 "rt_water_vis.hlsli: the lens by the sheet as it is drawn");
    ok &= expect(holds(body(shader("rt_common.hlsli"), "bool rt_clear_under("), "if (rt_eye_sheet() && named.x != 0u && (") &&
                     holds(body(shader("rt_common.hlsli"), "bool rt_clear_under("), "== kClassWater) {\n        return dot(g_eye_sea.xyz, rt_eye_ray(g_ray, float2(pixel) + 0.5f)) > 0.0f;"),
                 "rt_common.hlsli: a look that rises to a level sheet is under it");
    // Asked on such a frame alone: a sea's own frames and all others take none of it.
    const auto on_sheets_alone = [](const std::string& text) {
        return holds(text, "[branch] if (g_pass.x == 1u && rt_eye_sheet()) {\n            s_sheet_over = water_sheet_over(table_items());\n") &&
               holds(text, "[branch] if (rt_eye_sheet()) {\n            under = water_sheet_begins_under(centre, s_sheet_over);\n");
    };
    std::string every = vis;
    if (const std::size_t at = every.find("g_pass.x == 1u && rt_eye_sheet()) {\n            s_sheet"); at != std::string::npos) {
        every.replace(at, std::strlen("g_pass.x == 1u && rt_eye_sheet()"), "g_pass.x == 1u");
    }
    ok &= expect(on_sheets_alone(vis) && !on_sheets_alone(every), "rt_primary_vis.hlsl: the look at the sheet on a sheet's frame alone; planted: on every one is refused");
    // The camera sinks through a sheet, a look down the picture every 0.1 degree. What each shows: the sheet where it met it from the lens on, from
    // over it or under it, or else what lies on the lens's side. `game` the game's own height of the water over the sheet's.
    struct Seen {
        int wrong = 0;     // looks of the other side than their lens is on, or a sheet that lies behind it
        int leap = 0;      // the most that go under from one height to the next, half a unit on
        int half = 0;      // heights with both sides in the picture
    };
    constexpr double kLens = 25.0, kRad = 3.14159265 / 180.0;
    const auto sink = [&](double game, bool from_eye) {
        Seen seen;
        int before = 0;
        for (double over = 20.0; over >= -20.0; over -= 0.5) {
            int below = 0, all = 0;
            for (double pitch = -24.0; pitch <= 21.0; pitch += 0.1) {
                const double rise = std::sin(pitch * kRad), met = std::abs(rise) > 1e-9 ? -over / rise : -1.0;
                const bool shows = met >= (from_eye ? 0.0 : kLens);                             // the sheet itself
                const bool under = shows ? rise > 0.0 : over - game + (from_eye ? 0.0 : kLens) * rise < 0.0;
                const bool lens_under = over + kLens * rise < 0.0;
                seen.wrong += under != lens_under || (shows && met < kLens) ? 1 : 0;
                below += under ? 1 : 0;
                ++all;
            }
            seen.half += below != 0 && below != all ? 1 : 0;
            seen.leap = std::max(seen.leap, 100 * (below - before) / all);
            before = below;
        }
        return seen;
    };
    const Seen now = sink(0.0, false), by_game = sink(2.0, false), whole = sink(0.0, true);
    std::printf("through a drawn sheet: %d looks wrong, %d %% at most at once; by the game's height %d wrong; by the eye %d %% at once\n", now.wrong, now.leap, by_game.wrong,
                whole.leap);
    ok &= expect(now.wrong == 0 && now.leap <= 10 && now.half > 30, "the picture goes under a drawn sheet by its line, not whole");
    ok &= expect(by_game.wrong > 100, "planted: by the game's own height 2 units off the sheet some looks are of the wrong side");
    return ok & expect(whole.leap > 50, "planted: by the eye as a point the picture goes over whole");
}

// In the sea's face each pixel is of the side its look begins on (rt_frame.hlsli rt_eye_halves): every pass that asks whether the eye is under
// water asks rt_eye_under, told the pixel's side first. Planted: a pass that reads the frame's bit has the whole picture go over at once.
bool each_pixel_is_of_its_own_side_of_the_sea() {
    bool ok = expect(holds(body(shader("rt_frame.hlsli"), "bool rt_eye_under()"), "return ((g_more.z & 4096u) != 0u) != s_rt_eye_other;"),
                     "rt_frame.hlsli: the pixel's side stands over the eye's");
    for (const char* const name : {"rt_apply.hlsl", "rt_sun.hlsl", "rt_lights.hlsl", "rt_line_group.hlsli", "rt_lines.hlsli", "rt_air.hlsli", "rt_volume.hlsl", "rt_scatter.hlsl",
                                   "rt_clear.hlsl", "rt_clear_time.hlsl", "rt_transmit.hlsl"}) {
        const std::string text = shader(name);
        const bool told = holds(text, "rt_eye_side((") || holds(text, "rt_eye_side_clear(") || holds(text, "rt_eye_side_column(") || std::string(name) == "rt_lines.hlsli";
        ok &= expect(told && !holds(text, "g_more.z & 4096u") && !holds(text, "g_more.z & (4096u"), (std::string(name) + ": the water by the pixel's own side").c_str());
    }
    ok &= expect(holds(shader("rt_water_vis.hlsli"), "const float from = rt_eye_halves() ? kEyeLens : 0.0f;"), "rt_water_vis.hlsli: the look at the sea begins at the lens");
    // Turned the other way round the sea was drawn from over it as its underside and from under it as its top.
    // In the pixel's own look and in the short ones by the eye alike.
    for (const char* const look : {"bool water_rings_seen(", "bool water_ring_near("}) {
        ok &= expect(holds(body(shader("rt_water_vis.hlsli"), look), "under = query.CommittedTriangleFrontFace() != ring_wound_under(ring);"),
                     "rt_water_vis.hlsli: a face of the sea wound down into it shows its front from over it");
    }
    ok &= expect(constant(shader("rt_frame.hlsli"), "kEyeLens") == 25.0, "rt_frame.hlsli kEyeLens is rt_walk.h's kRtEyeLens");
    // A look that meets no water is of the side it begins on: the camera's, by one short look a tile through the sea as it is drawn, or the other where the
    // look goes through the sea before the lens. Both looks on a frame of halves alone. Planted: either of them asked on every frame.
    const auto asked_on_halves_alone = [](const std::string& vis) {
        const auto once = [&vis](const char* what) { return vis.find(what) != std::string::npos && vis.find(what, vis.find(what) + 1u) == std::string::npos; };
        return once("water_eye_under(table_items()") && once("water_begins_under(") &&
               holds(vis, "else if (g_pass.x == 1u && g_pass.y == 1u && rt_eye_halves()) {\n            s_eye_under = water_eye_under(table_items());\n        }\n") &&
               holds(vis, "else if (g_pass.y == 1u && rt_eye_halves()) {\n            under = water_begins_under(centre, table_items(), s_eye_under);\n        }\n");
    };
    const std::string vis = shader("rt_primary_vis.hlsl");
    ok &= expect(asked_on_halves_alone(vis), "rt_primary_vis.hlsl: the short looks at the sea by the eye are asked on a frame of halves alone");
    for (const char* const asks : {"g_pass.y == 1u && rt_eye_halves()) {\n            s_eye_under", "g_pass.y == 1u && rt_eye_halves()) {\n            under"}) {
        std::string every = vis;
        if (const std::size_t guard = every.find(asks); guard != std::string::npos) {
            every.replace(guard, std::strlen("g_pass.y == 1u && rt_eye_halves()"), "g_pass.y == 1u");
        }
        ok &= expect(!asked_on_halves_alone(every), "planted: such a look on an ordinary frame is refused");
    }
    const std::string sea = shader("rt_water_vis.hlsli");
    ok &= expect(constant(sea, "kEyeLook") == 40.0, "rt_water_vis.hlsli kEyeLook is the lens and the wind's waves together");
    ok &= expect(holds(sea, "2.0f * kEyeLook, items, t, under) ? t > kEyeLook : g_eye_sea.w < 0.0f;") && holds(sea, "kEyeLens, items, t, under) ? !under : eye_under;") &&
                     holds(shader("rt_surface.hlsl"), "over.a == 0.0f ? rt_empty_under(over) : rt_look_under(pixel);"),
                 "a look that meets no water is of the side it begins on, by the sea as it is drawn");
    // Every reader of the surfaces has that side, not the filter's alone: with the denoiser of Ray Reconstruction g_pass.y is 0, and by it the
    // empty pixels fell back to the still plane.
    ok &= expect(holds(shader("rt_surface.hlsl"), "const float4 over = g_pass.w != 0u ? g_clear_guide.Load(int3(pixel, 0))") &&
                     holds(shader("rt_surface.hlsl"), "[branch] if (rt_eye_halves() && (!second || p.guide.a != 0.0f)) {"),
                 "rt_surface.hlsl: the side of every pixel, whoever reads it");
    // The air's volume: a column is of its middle pixel's side, its integral says so, and a pixel by the water's line reads its own side's
    // columns alone. Planted: a column by the still plane (Bonefin's sky went blue at once), and the four columns about a pixel as they come.
    const std::string air = shader("rt_air.hlsli");
    const auto columns_by_the_pixel = [](const std::string& text) {
        return holds(body(text, "void rt_eye_side_column("), "rt_eye_side((uint(sides.Load(int3(int2(middle), 0)).b * 255.0f + 0.5f) & kSurfaceUnder) != 0u);") &&
               holds(body(text, "bool air_column("), "return under == rt_eye_under();") &&
               holds(body(text, "float4 rt_air_seen("), "[branch] if (rt_eye_halves()) {\n        own = air_own(");
    };
    ok &= expect(columns_by_the_pixel(air) && holds(shader("rt_scatter.hlsl"), "rt_air_told(") && holds(shader("rt_scatter.hlsl"), "rt_eye_side_column(g_sides, id.xy);") &&
                     holds(shader("rt_volume.hlsl"), "rt_eye_side_column(g_sides, froxel.xy);"),
                 "the air's columns are of the pixels' sides, and a pixel reads its own side's");
    for (const auto& [from, to] : {std::pair{"rt_eye_side((uint(sides.Load(int3(int2(middle), 0)).b * 255.0f + 0.5f) & kSurfaceUnder) != 0u);", "rt_eye_side(rt_look_under(middle));"},
                                   std::pair{"return under == rt_eye_under();", "return true;"}}) {
        std::string planted = air;
        if (const std::size_t at = planted.find(from); at != std::string::npos) {
            planted.replace(at, std::strlen(from), to);
        }
        ok &= expect(!columns_by_the_pixel(planted), "planted: columns by the still plane, or read across the line, are refused");
    }
    // Sea Slide's water is tilted by up to 14 degrees (0.0025 x 100). The eye 3 under a face that falls away before it, a look 5 degrees up: it is out of
    // the water before the lens. Planted: by the level plane at the eye the look still begins in it, and the sky there was water.
    const double tilt = std::atan(0.0025 * 100.0), up = 5.0 / 57.29578;
    ok &= expect(25.0 * std::sin(up) - (3.0 - 25.0 * std::tan(tilt)) > 0.0 && 25.0 * std::sin(up) - 3.0 < 0.0, "a look out through a tilted wave begins over it");
    return ok;
}

// Thin water keeps a slight cyan: a pond, a shore's shallows and a fall are seen to be water.
bool thin_water_keeps_a_slight_cyan() {
    const std::string text = shader("rt_transmit.hlsl");
    bool ok = expect(holds(text, "static const float kThinWaterWay = 150.0f;") &&
                         holds(text, "seen * water_through(medium, way) * thin + own") &&
                         holds(text, "seen *= thin_water_tint(m, sheet, kThinFallWay);"),
                     "rt_transmit.hlsl: thin water, a fall with it, is tinted as kThinWaterWay of it");
    // Of red a quarter goes over a fall's way, a fifteenth at a shore; green keeps over 9/10.
    const double red = std::exp(-600.0 * 0.154 / 0.0565 / 6000.0), green = std::exp(-600.0 / 6000.0);
    ok &= expect(red > 0.75 && red < 0.9 && green > 0.9, "a slight cyan, no more");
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

// One rule for every signal's history (rt_history.hlsli): no pixel's own ray widens what its history is held in, the share a
// change takes is graded , a spike meets one limit, and a history older than a quarter of a
// second counts for little until it is seen again (rt_revalidated, the walk's kRtLongGap).
bool every_history_forgets_by_one_rule() {
    bool ok = true;
    for (const char* file : {"rt_clear_time.hlsl", "rt_history.hlsli"}) {
        const std::string text = shader(file);
        ok &= expect(!text.empty() && !holds(text, "min(raw.") && !holds(text, "min(raw, ") && !holds(text, "min(least, raw") && !holds(text, "max(most, raw") && !holds(text, "max(high, own"),
                     (std::string(file) + ": no ray widens its own hold").c_str());
        if (std::string_view(file) != "rt_history.hlsli") {
            ok &= expect(holds(text, "rt_revalidated("), (std::string(file) + ": a history over a quarter of a second old is young").c_str());
        }
    }
    const std::string frame = shader("rt_frame.hlsli");
    std::istringstream walk_in = source_file(g_root + "/runtime/src/render/core/rt_walk.h");
    std::stringstream walk;
    walk << walk_in.rdbuf();
    // A spike's limit: the clear layer's and the air's by a ray's own light.
    // None by the sky's light: that took a night stage's bounce and a lamp's small bright core out of the picture.
    // A clear pixel the checkerboard left out is hidden by the same test as a traced one, never by its history alone, and is never filled from
    // a hidden one: else a body moving in front of water wears a dotted rim of the water that was there.
    ok &= expect(holds(shader("rt_clear_time.hlsl"), "const bool hidden = skipped && guide.a != 0.0f && rt_clear_hidden(pixel, guide.r);") &&
                     holds(shader("rt_clear_time.hlsl"), "if ((raw.a <= 0.0f && (!skipped || hidden)) || guide.a == 0.0f") &&
                     holds(shader("rt_checker.hlsli"), "if (rt_checker_same_surface(guide, other) && !rt_clear_hidden(at, other.r)) {") &&
                     holds(shader("rt_common.hlsli"), "away > drawn_z + max(kClearSlack * drawn_z, 1.0f) * 1.001f") &&
                     holds(shader("rt_transmit.hlsl"), "-s.at.z > drawn_z + slack * 1.001f"),
                 "a left out clear pixel is hidden as a traced one is");
    ok &= expect(holds(shader("rt_clear_time.hlsl"), "rt_outlier(") && holds(shader("rt_volume.hlsl"), "rt_outlier(") &&
                     !holds(shader("rt_history.hlsli"), "if (has > usual) {"),
                 "each signal's one way with a spike");
    for (const char* file : {"rt_denoise_common.hlsli", "rt_apply.hlsl", "rt_reflect_out.hlsl", "rt_frame.hlsli"}) {
        const std::string text = shader(file);
        ok &= expect(!text.empty() && !holds(text, "rt_lone_most(") && !holds(text, "rt_indirect_held("), (std::string(file) + ": no light is cut on its way").c_str());
    }
    // What is no number is none before a limit is laid on it: min hands back the limit instead (rt_safe.hlsli), and one bad frame lit a stage
    // with sixty thousand times white.
    const std::string bounce = shader("rt_indirect.hlsl"), lamps = shader("rt_lights.hlsl"), mirrors = shader("rt_reflect.hlsl");
    ok &= expect(holds(bounce, "fresh.light = rt_radiance(fresh.light, kMostWeight);") && holds(bounce, "rt_radiance(shown, kMostWeight)") &&
                     holds(bounce, "min(rt_finite(r.w), kMostWeight)") && holds(lamps, "min(rt_finite(kept.weight), 60000.0f)") &&
                     holds(lamps, "rt_radiance(spec, 32.0f)") && holds(mirrors, "rt_radiance(ray.weight * seen, 64.0f)"),
                 "no light that is no number becomes the most there is");
    // Skin is lit by the light's own hue, on the screen, in a ray's hit, in the light cache and in the reference.
    for (const char* file : {"rt_apply.hlsl", "rt_shade.hlsli", "rt_sharc.hlsl", "rt_reference_paths.hlsli", "../pbr/surface_closure.hlsli"}) {
        const std::string text = shader(file);
        ok &= expect(!text.empty() && !holds(text, "pbr_flesh_light("), (std::string(file) + ": skin takes the light's hue").c_str());
    }
    return ok & expect(holds(frame, "static const uint kLongGap = 1u << 25u;") && holds(walk.str(), "kRtLongGap = 1u << 25u;"), "the long gap's bit on both sides");
}

// Whether a value is a number is asked of its bits (rt_safe.hlsli rt_is_finite): dxc's fast math may take isfinite, isnan and isinf for
// answered and leave them out, and what a pass keeps for the next frame then keeps a NaN for good, a spot that never goes.
bool a_number_is_told_by_its_bits() {
    bool ok = true;
    std::size_t read = 0;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(g_root + "/runtime/shaders")) {
        const std::string kind = entry.path().extension().string();
        if (!entry.is_regular_file() || (kind != ".hlsl" && kind != ".hlsli")) {
            continue;
        }
        ++read;
        std::istringstream in = source_file(entry.path());
        for (std::string line; std::getline(in, line);) {
            const std::string code = line.substr(0, line.find("//"));
            for (const std::string ask : {"isfinite(", "isnan(", "isinf("}) {
                const std::size_t at = code.find(ask);
                ok &= expect(at == std::string::npos || (at > 0 && (code[at - 1] == '_' || std::isalnum(static_cast<unsigned char>(code[at - 1])))),
                             (entry.path().filename().string() + ": " + ask + ") may be compiled away, rt_is_finite reads the bits").c_str());
            }
        }
    }
    // A distance is held inside a half float's range before it is rounded to one: over it Metal has an infinity where Direct3D has the most there is. Planted: without.
    const std::string surface = shader("rt_surface.hlsl");
    ok &= expect(holds(surface, "return f16tof32(f32tof16(min(away, kHalfMost)));") && !holds(surface, "f16tof32(f32tof16(hit.t))") && !holds(surface, "f16tof32(f32tof16(t))"),
                 "rt_surface.hlsl: a far surface keeps a distance");
    return ok & expect(read > 60, "the shaders are read");
}

// What the clear layer averages is light (rt_clear.hlsl, rt_clear_time.hlsl): the tone is laid on the average, once.
bool the_clear_layer_averages_light() {
    const std::string clear = shader("rt_clear.hlsl"), time = shader("rt_clear_time.hlsl"), filter = body(time, "void main(uint3 group"), put = body(time, "void put(");
    return expect(holds(clear, "as_light ? max(colour, 0.0f) : rt_tone(colour)") && !filter.empty() && !holds(filter, "rt_tone(") &&
                      holds(put, "rt_tone(light)"),
                  "rt_clear_time.hlsl: light in the history, the tone on its average") &
           [&clear] {
               // How far the mirror's ray went goes with the colour, on every way out of the pass: a pixel with the one and not the other would hold what an
               // older frame, or another image in the same memory, left there. 0 where there was no ray or it met the sky. Planted: a way out that
               // writes the colour alone; the sky's own reach told as a thing's.
               const auto told = [](const std::string& text) {
                   std::size_t alone = 0u;
                   for (std::size_t at = text.find("g_out["); at != std::string::npos; at = text.find("g_out[", at + 1u)) {
                       ++alone;
                   }
                   return alone == 1u && holds(body(text, "void clear_told("), "g_out[id] = colour;") && holds(body(text, "void clear_told("), "g_mirror_way[id] = mirror_way;") &&
                          holds(text, "const float mirror_way = l.hit ? clamp(l.far_, 1.0f, kMirrorWayMost) : 0.0f;") && holds(text, "foam ? sheet_a : cover)), mirror_way);");
               };
               std::string colour_alone = clear, sky_too = clear;
               const std::string way_out = "clear_told(id.xy, rt_finite(float4(seen_under, 1.0f)), 0.0f);", hit = "l.hit ? clamp(l.far_";
               const std::size_t at = colour_alone.find(way_out), from = sky_too.find(hit);
               return expect(at != std::string::npos && from != std::string::npos && told(clear) &&
                                 !told(colour_alone.replace(at, way_out.size(), "g_out[id.xy] = rt_finite(float4(seen_under, 1.0f));")) &&
                                 !told(sky_too.replace(from, hit.size(), "l.met ? clamp(l.far_")),
                             "rt_clear.hlsl: the way to what the mirror shows, wherever the colour is");
           }();
}

// A pass's group keeps little (rt_tile.hlsli): a processor runs as many groups at a time as its shared memory holds, and 16 KB a group
// (the planted fault: the same tile unpacked) left room for two. Counted from the text: each groupshared array's elements by its words.
bool a_groups_memory_is_small() {
    const auto bytes_of = [](const std::string& text) {
        std::map<std::string, double> sides;
        for (const char* name : {"kGroupSide", "kTile", "kTileMost", "kWidestKept", "kTileGroup", "kLitSide", "kTileSide"}) {
            const std::string is = std::string(name) + " = ";
            const std::size_t at = text.find(is);
            if (at == std::string::npos) {
                continue;
            }
            const std::string value = text.substr(at + is.size(), text.find_first_of(";,", at) - at - is.size());
            const double group = sides.count("kGroupSide") != 0u ? sides["kGroupSide"] : 8.0;
            sides[name] = value == "kGroupSide + 4"   ? group + 4.0
                          : value == "kTileGroup + 2" || value == "kTileGroup + 4" ? sides["kTileGroup"] + std::atof(value.c_str() + 13)
                          : value == "(kGroupSide + 8) * (kGroupSide + 8)" || value == "(kGroupSide + 4 * kWidestKept) * (kGroupSide + 4 * kWidestKept)"
                              ? (group + 8.0) * (group + 8.0)
                              : std::atof(value.c_str());
        }
        double bytes = 0.0;
        for (std::size_t at = text.find("\ngroupshared "); at != std::string::npos; at = text.find("\ngroupshared ", at + 1u)) {
            const std::string line = text.substr(at + 13u, text.find(';', at) - at - 13u);
            const std::string type = line.substr(0u, line.find(' '));
            const double words = type.back() >= '2' && type.back() <= '4' ? type.back() - '0' : 1.0;
            const double many = holds(line, "[kTile * kTile]") ? sides["kTile"] * sides["kTile"] : holds(line, "[kTileMost]") ? sides["kTileMost"]
                                : holds(line, "[kTileSide * kTileSide]") ? sides["kTileSide"] * sides["kTileSide"]
                                : holds(line, "[kLitSide * kLitSide]") ? sides["kLitSide"] * sides["kLitSide"] : 1.0;
            bytes += 4.0 * words * many * static_cast<double>(1 + std::count(line.begin(), line.end(), ','));  // each name of one declaration
        }
        return bytes;
    };
    bool ok = expect(bytes_of("x\ngroupshared uint a, b, c;\ngroupshared uint2 d;\n") == 20.0, "every name of a declaration is counted");
    const struct {
        const char* file;
        double most;
    } filters[] = {{"rt_raw_hold.hlsl", 7200.0}};
    for (const auto& filter : filters) {
        const double bytes = bytes_of(shader(filter.file));
        std::printf("  %s: %.0f bytes a group\n", filter.file, bytes);
        ok &= expect(bytes >= 4.0 && bytes <= filter.most, filter.file);
    }
    return ok && expect(bytes_of("\nstatic const int kGroupSide = 16, k = 1;\nstatic const int kTile = kGroupSide + 4;\ngroupshared float2 a[kTile * kTile];\ngroupshared float3 "
                                 "b[kTile * kTile];\ngroupshared float4 c[kTile * kTile];\ngroupshared float d[kTile * kTile];\n") == 16000.0,
                        "the unpacked tile is told");
}


// A ray that lights something takes the sun in a hit's mirror from every side (rt_reuse_tests.cpp a_highlight_lights_every_way has the numbers); a
// mirror's own ray sees the highlight. Planted: the highlight for all of them.
bool a_highlight_is_no_speck() {
    const auto changed = [](std::string text, const std::string& from, const std::string& to) { return text.replace(text.find(from), from.size(), to); };
    const auto seen_wide = [](const std::string& shade, const std::string& mirror) {
        return holds(shade, "pbr_lit_by(s, rt_sun_spread() + s_rt_lobe_wide)") && holds(mirror, "s_rt_lobe_wide = roughness >= 0.03f ? 2.0f * roughness * roughness : 0.0f;");
    };
    std::string lit = body(shader("rt_shade.hlsli"), "float3 rt_hit_lit(");
    const std::string ask = "if (lighting && (options & kRtShadeLampsShown) == 0u) {\n        lights += pbr_mirrors(look) * square * (max(l.z, 0.0f) / kPbrPi);\n    } else {";
    const bool good = holds(lit, ask.c_str());
    const std::size_t at = lit.find(ask);
    return expect(good && !holds(at == std::string::npos ? lit : lit.replace(at, 11u, "if (false &&"), ask.c_str()), "rt_shade.hlsli: a chrome pipe's highlight is no speck on the wall it lights") &
           expect(seen_wide(shader("rt_shade.hlsli"), shader("rt_reflect.hlsl")) && !seen_wide(shader("rt_shade.hlsli"), changed(shader("rt_reflect.hlsl"), "2.0f * roughness * roughness : 0.0f", "0.0f : 0.0f")),
                  "rt_reflect.hlsl: nor on the brushed metal that mirrors it");
}

// A clear stone's tint is as strong as its row says: gem_hue takes a colour's direction alone, and by it alone a nearly white row dyed
// Battlerock's crystal and the bars round Gateway's Grand Star deep blue. Planted: the whole hue for every row.
bool a_pale_stone_is_tinted_palely() {
    const auto one_rule = [](const std::string& transmit) {
        return holds(transmit, "tint_share = clear_cut && !silver && !deep_stone ? shown * gem_tint_share(cast_high, cast_low) : 1.0f;") &&
               holds(transmit, "lerp(float3(1.0f, 1.0f, 1.0f), gem_hue(placed_cast), tint_share)") &&
               holds(transmit, "(shown < 1.0f ? kGemOwnClear : lerp(kGemOwnHue, kGemOwnMost, against)) * held * tint_share);") &&
               holds(transmit, "passed += tint_share * min(rim, 1.0f) * kGemLeast * held * own");
    };
    const std::string text = shader("rt_transmit.hlsl");
    std::string dyed = text;
    const std::string call = "shown * gem_tint_share(cast_high, cast_low) : 1.0f;";
    const std::size_t at = dyed.find(call);
    dyed = at == std::string::npos ? dyed : dyed.replace(at, call.size(), "1.0f : 1.0f;");
    return expect(one_rule(text) && !one_rule(dyed), "rt_transmit.hlsl: a clear stone is tinted by as much as its row's colour is saturated");
}

// What a dull surface mirrors of the sky has the hue of the sky's light, on the screen, in a mirror and in the reference; a polished one
// shows the picture (rt_sky.hlsli rt_sky_mirrored). Planted: the picture for every lobe.
bool a_dull_mirror_takes_the_skys_light() {
    const auto one_rule = [](const std::string& mirror) {
        return holds(mirror, "lerp(look_.shown, rt_sky_unglowed(look_.shown, dir), clear_ ? 0.0f : 1.0f - made.metalness);") &&
               holds(mirror, "float3 end = rt_sky_mirrored(there, roughness, clear_ ? 1.0f : mirrors);") &&
               holds(shader("rt_environment.hlsli"), "rt_sky_mirrored(rt_sky_lit(rt_sky_picture_by(linear_, dir), dir), roughness, 1.0f)") &&
               holds(shader("rt_reference_paths.hlsli"), "sent = lighting ? rt_sky_lighting(l.shown) : rt_sky_mirrored(l.shown, roughness, 1.0f);") &&
               holds(body(shader("rt_sky.hlsli"), "float3 rt_sky_mirrored("), "max(smoothstep(0.2f, 0.5f, roughness), 1.0f - smoothstep(0.1f, 0.3f, share))");
    };
    std::string plain = shader("rt_reflect.hlsl");
    const std::string call = "rt_sky_mirrored(there, roughness, ";
    const std::size_t at = plain.find(call);
    plain = at == std::string::npos ? plain : plain.replace(at, call.size(), "(there, ");
    // The glow a dim stage is lit by lies on no paint as a mirrored veil. Planted: it does.
    std::string veiled = shader("rt_reflect.hlsl");
    const std::string bare = "rt_sky_unglowed(look_.shown, dir)";
    const std::size_t glow = veiled.find(bare);
    veiled = glow == std::string::npos ? veiled : veiled.replace(glow, bare.size(), "look_.shown");
    return expect(one_rule(shader("rt_reflect.hlsl")) && !one_rule(plain) && !one_rule(veiled), "rt_sky.hlsli: brown wood in the shade is not navy with the painted sky's blue");
}

// A metal in a metal shows what its own mirror ray met (rt_reflect.hlsl, rt_shade.hlsli rt_hit_lit kRtShadeMirrorGiven), once: the sky it
// would have seen without that ray is not laid over it, and a lamp that ray meets is seen there, for no other way brings it.
bool a_traced_mirror_takes_the_skys_place() {
    // What a hit of a mirror ray is asked for: the metal itself its lamps' rays and that its mirror is given, what its mirror met the lamps it
    // shows, both the sun's ray. Planted: each of the two words left out.
    const auto metals_flags = [](const std::string& text) {
        const std::string call = text.substr(std::min(text.find("rt_hit_radiance_with(bounce,"), text.size()), 400u), ask = call.substr(0u, call.find("metal_hit ? o : bounce_o"));
        return holds(ask, "metal_hit ? kRtShadeSunRay | lamp_ray | given : kRtShadeSunRay | kRtShadeLighting | kRtShadeLampsShown");
    };
    const auto without = [](std::string text, const std::string& word) {
        const std::size_t at = text.find(word, text.find("rt_hit_radiance_with(bounce,"));
        return at == std::string::npos ? text : text.erase(at, word.size());
    };
    const std::string shade = shader("rt_shade.hlsli"), mirror = shader("rt_reflect.hlsl"), lit = body(shade, "float3 rt_hit_lit(");
    const std::string bounce = body(mirror, "void reflect_at(uint2 px");
    return expect(holds(lit, "const float3 seen = given ? o : d + (lighting ? o : rt_environment_sky(") && holds(lit, "given = (options & kRtShadeMirrorGiven) != 0u;"),
                  "rt_shade.hlsli: the light a mirror's ray brought is what the mirror shows") &
           expect(holds(mirror, "given = kRtShadeMirrorGiven;") && metals_flags(mirror) && !metals_flags(without(mirror, "lamp_ray | given")) && !metals_flags(without(mirror, " | kRtShadeLampsShown")),
                  "rt_reflect.hlsl: a metal whose mirror way was traced says so, and the lamps on it are seen") &
           expect(constant(shade, "kRtShadeMirrorGiven") == 64.0 && constant(shade, "kRtShadeLampsShown") == 128.0 && !bounce.empty(), "each option its own bit");
}

// A thing that bends keeps its history (rt_same_surface.hlsli rt_footprint): a limb that turns by 30 degrees a frame, its normal then found
// among the four pixels about where it was. Asked to face as the eye's turn alone would have it, the planted fault, no tap is its own.
bool a_bending_surface_keeps_its_history() {
    const std::string same = shader("rt_same_surface.hlsli");
    bool ok = expect(holds(same, "float best = kRtTurnMost;") && constant(same, "kRtTurnMost") == 0.8, "rt_same_surface.hlsli: the turn a moving surface may take");
    for (const char* file : {"rt_clear_time.hlsl"}) {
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

// One light drawn for many (rt_lights.hlsl lamp_shows, rt_shade.hlsli rt_grid_one): however near the chance it is drawn by comes to what it
// shows, the mean is what they all show, for the kept one is shown whole over its own chance. Three lights, the second in shadow, the third's
// highlight four times its body's light and left out of the chance (a broad lobe's, as it once was). Planted: the chance taken for what is shown.
// The chance is what each shows whole, a rough face's highlight too (gold6 D-3: left out of it, a lamp whose wide highlight lay where
// its light on the body was weak was drawn seldom and shown over that small chance, and the street's stones sparkled): the second sum
// below draws by what is shown and its spread about the mean is far under the first's. Planted: the broad highlight left out again.
bool one_light_stands_for_all() {
    const std::string lights = shader("rt_lights.hlsl"), shade = shader("rt_shade.hlsli"), transmit = shader("rt_transmit.hlsl");
    bool ok = expect(holds(lights, "if (!on.shines || facing <= 1e-3f) {") && !holds(lights, "on.broad") && !holds(lights, "kLampBroad") &&
                         holds(lights, "g_lamp_shine = lays > 0.0f ? lamp_highlight(g_lamp_on, index, light, place, at, n, false) : float3(0.0f, 0.0f, 0.0f);") &&
                         holds(lights, "return lays > 0.0f ? lays * g_lamp_on.body + dot(g_lamp_shine, kLuminance) : 0.0f;") &&
                         holds(lights, "const float3 whole = lamp_highlight(on, kept.index, kept.light, kept.place, s.at, s.smooth_, true);"),
                     "rt_lights.hlsl: every highlight is in the draw and in the light shown");
    ok &= expect(holds(body(shade, "bool rt_grid_one("), "light *= sum / rt_lum(light) * rt_lamp_water(place.xyz - at);") && holds(transmit, "lit = rt_grid_one(last.l.h.at,") &&
                     holds(transmit, "lit = rt_grid_whole_light(lamps, k, lamp_self,") && holds(transmit, "rt_grid_whole_took(lamps, light, through);"),
                 "rt_shade.hlsli rt_grid_one: the light drawn carries all of theirs");
    // Behind glass every light of the cell counts, and the strongest two have a ray each (rt_strong.hlsli, whose light rt_reuse_tests.cpp asks), in
    // the light a hit takes and in the highlights on a clear face alike. Planted: a walk that ends before its rays.
    const auto by_the_strongest = [](const std::string& text, const std::string& walk) {
        return holds(body(text, "RtGridWhole rt_grid_whole_begin("), "g.turns = g.run.y + (shadowed ? min(g.run.y, kStrongRays) : 0u);") &&
               holds(body(text, "bool rt_grid_whole_light("), "if (asks && !rt_strong_asks(g.strong, k - g.run.y, which)) {") &&
               holds(body(text, "float3 rt_grid_glints("), "const uint turns = run.y + min(run.y, kStrongRays);") && holds(walk, "one_lamp ? 1u : lamps.turns;");
    };
    const auto planted_in = [](std::string text, const std::string& from, const char* to) {
        const std::size_t at = text.find(from);
        return at == std::string::npos ? text : text.replace(at, from.size(), to);
    };
    ok &= expect(by_the_strongest(shade, transmit) && !by_the_strongest(planted_in(shade, "run.y + min(run.y, kStrongRays)", "run.y"), transmit) &&
                     !by_the_strongest(shade, planted_in(transmit, "lamps.turns", "lamps.run.y")),
                 "rt_shade.hlsli: the lamps behind glass, the strongest two by their rays");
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
    const std::string lights = shader("rt_lights.hlsl"), mirror = shader("rt_reflect.hlsl"), indirect = shader("rt_indirect_ray.hlsli") + shader("rt_indirect.hlsl"), sun = shader("rt_sun.hlsl");
    const std::string sharc = shader("rt_sharc.hlsl"), shade = shader("rt_shade.hlsli"), transmit = shader("rt_transmit.hlsl"), clear = shader("rt_clear.hlsl");
    bool ok = expect(holds(lights, "!shadow_walk(from, aim, reach, kMaskSolid | kMaskCutout, slot, true);") && holds(lights, "j < kLampOthers; ++j") && constant(shader("rt_lights_reuse.hlsli"), "kLampOthers") == 2.0 &&
                         holds(lights, "if (j != 0u && level >= 2u && count != 0u && others[0].count >= rt_lasts(kLampsSure, rate)) {"),
                     "rt_lights.hlsl: a lamp's shadow by the one walk; the neighbours' reservoirs all asked but where its own is long (one alone showed its grain, 12-19), "
                     "Low's too (its own alone flickered on a street of lamps: gold6 D-6)");
    // Sixteen of the lamps that reach the group are candidates at High and Ultra, four below, and where there are more no pixel shows a sum that was only guessed at.
    // Planted: four at every preset; the few's sum taken for all of them; four that stand for four.
    const auto candidates = [&](const std::string& text) {
        return holds(text, "const uint words = min((lights + 31u) >> 5u, 16u);") && holds(text, "reaching += countbits(s_reach[w]);") && holds(text, "const uint most_tries = level >= 3u ? kLampTries : kLampTriesFew;") &&
               holds(text, "const bool some = reaching > most_tries;") && holds(text, "const uint tries = some ? most_tries : reaching;") && holds(text, "canon.count = min(float(some ? tries : lights), kLampsStand);") &&
               holds(text, "if (some && passed++ != lamp_tried(tried, tries, reaching, start)) {") && holds(text, "sum *= some ? float(reaching) / float(tries) : 1.0f;") &&
               holds(text, "all_shown = some ? 0.0f : lamp_all_shown(arrives);") && constant(shader("rt_lights_reuse.hlsli"), "kLampTries") == 16.0 && constant(shader("rt_lights_reuse.hlsli"), "kLampTriesFew") == 4.0;
    };
    const auto without = [](std::string text, const std::string& from, const std::string& to) { return text.replace(std::min(text.find(from), text.size()), from.size(), to); };
    ok &= expect(candidates(lights) && !candidates(without(lights, "level >= 3u ? kLampTries : kLampTriesFew", "kLampTriesFew")) && !candidates(without(lights, "some ? 0.0f : lamp_all_shown(arrives)", "lamp_all_shown(arrives)")) &&
                     !candidates(without(lights, "some ? float(reaching) / float(tries) : 1.0f", "1.0f")),
                 "rt_lights.hlsl: sixteen of the lamps that reach the group are candidates, four below High");
    // What a face mirrors is let go of sooner than the body's light where it changes, and where the face that showed its image a frame ago mirrored another place.
    // Planted: faces that hold as long as the body; the image's place never asked for.
    const std::string pack = shader("rt_nrd_pack.hlsl");
    const auto lets_go = [](const std::string& text) {
        return holds(text, "kNrdChanging = 0.3f, kNrdChangingFaces = 0.1f;") && holds(text, "specular_trust = own ? kNrdChangingFaces : 1.0f;") &&
               holds(text, "specular_trust = min(specular_trust, lerp(1.0f, kNrdChangingFaces, light.changing));") &&
               holds(text, "nrd_trust_turned(image_missed(pixel, size, guide, motion, n, faced, light.way, rough), rough, kNrdImageStill)");
    };
    ok &= expect(lets_go(pack) && !lets_go(without(pack, "own ? kNrdChangingFaces", "own ? kNrdChanging")) && !lets_go(without(pack, "image_missed(pixel, size, guide, motion, n, faced, light.way, rough)", "0.0f")),
                 "rt_nrd_pack.hlsl: what a face mirrors of a changing thing, or by another place of a bent one, keeps a short history");
    ok &= expect(holds(mirror, "look_.faces == 0u && rt_metal_in_metal(look_.h)") && holds(mirror, "rt_sun_solid() |"),
                 "rt_reflect.hlsl: a hit's sun by the solid things alone only as rt_sun_solid says");
    // A lobe shows the shells and the particles on its way up to a roughness of 0.1 where it mirrors a twenty-fifth; in a wider one a lamp's halo laid
    // a second, paler highlight beside the lamp's own. Both are asked by one test. Planted: one of the two asked whatever the lobe.
    const auto fine_lobes = [](const std::string& text) {
        return constant(text, "kFineRough") == 0.1 && constant(text, "kBounceRough") == 0.35 && constant(text, "kFineLeast") == 0.04 && holds(text, "const bool fine = roughness <= kFineRough && mirrors >= kFineLeast, bounces = g_pass.y >= 2u && roughness <= kBounceRough && mirrors >= kFineLeast;") &&
               holds(text, "g_look_shells = fine;") && holds(text, "[branch] if (fine) {\n        const float3 bare = seen;\n        seen = mirror_sprites(");
    };
    const auto swapped = [](std::string text, const std::string& from, const std::string& to) {
        const size_t at = text.find(from);
        return at == std::string::npos ? std::string() : text.replace(at, from.size(), to);
    };
    const std::string all_shells = swapped(mirror, "g_look_shells = fine;", "g_look_shells = true;"), all_sprites = swapped(mirror, "[branch] if (fine) {\n", "{\n");
    ok &= expect(fine_lobes(mirror) && !all_shells.empty() && !fine_lobes(all_shells) && !all_sprites.empty() && !fine_lobes(all_sprites),
                 "rt_reflect.hlsl: the shells and the particles in the lobes that show them");
    ok &= expect(holds(shade, "if ((g_more.z & kRtHasWater) == 0u) {") && holds(indirect, "rt_water_way(from, dir,"), "rt_indirect.hlsl: no water in the scene, none walked for");
    ok &= expect(holds(sun, "rt_step_on_triangle(a.item - 1u, own_triangle, s.at, step_, kWithinEdge) * step_;") && holds(sun, "if (rt_part(kPartSun) >= 3u || rt_eye_under())"),
                 "rt_sun.hlsl: the corners read once, and both layers keep the tint and the caustics on their sun's way");
    // What was tried and showed on the films of 12-19 stays as it was: the sun's colour through water, every lamp through glass, three neighbours
    // of the bounce (two now: a full-size gather has four times the reservoirs), the faint glints. Planted: the sun by solid things alone whatever the scene, one lamp for glass.
    const auto keeps_colour = [](const std::string& text) { return holds(text, "return (g_more.z & kRtHasWater) == 0u ? kRtShadeSunSolid : 0u;"); };
    const auto whole_in_glass = [](const std::string& text) { return holds(text, "const bool one_lamp = way_kind == kWayWater, lamp_rays = rt_clear_lamp_rays(kMeetsGlass && !one_lamp);") && holds(text, "one_lamp ? 1u : lamps.turns;"); };
    const auto changed = [](std::string text, const std::string& from, const std::string& to) { return text.replace(text.find(from), from.size(), to); };
    ok &= expect(keeps_colour(shade) && !keeps_colour(changed(shade, "(g_more.z & kRtHasWater) == 0u ? kRtShadeSunSolid : 0u", "kRtShadeSunSolid")), "a scene with water keeps its colour in the mirrored sun");
    ok &= expect(whole_in_glass(transmit) && !whole_in_glass(changed(transmit, "one_lamp = way_kind == kWayWater", "one_lamp = true")) && holds(clear, "(water ? kRtShadeLightOne : kRtShadeLightWhole)"),
                 "one lamp stands for all in water alone");
    // The clear layer by its preset: High and Ultra ask rays of the lamps everywhere, Medium in water and falls alone, Low nowhere, and so do both of its passes in every
    // place that lights something by the lamps. Medium's glass takes a cell of the cache whole, sun and lamps, in place of rays. Planted: a ray cast in glass whatever the preset, in
    // each pass; Medium's glass with High's; the cell's sun counted a second time by a ray.
    const auto ladder = [](const std::string& s, const std::string& t, const std::string& c) {
        return holds(s, "return rt_part(kPartTransmit) >= (glass ? 3u : 2u);") && holds(s, "return glass && rt_part(kPartTransmit) == 2u;") &&
               !holds(t, "0xFFFFFFFFu, true)") && !holds(t, "kRtShadeSunRay | kRtShadeLightRay") && holds(t, "ray = lamp_rays && ray_reach > 1.0f;") &&
               holds(t, "sun_ray = !held && rt_sun_traced() && rt_hit_facing(last.l.h) > 0.0f;") && holds(t, "const uint turns = lit || held ? 0u :") &&
               holds(c, "(rt_clear_lamp_rays(glass) ? kRtShadeLightRay : 0u)") && holds(c, "rt_clear_from_cell(glass)");
    };
    ok &= expect(ladder(shade, transmit, clear) && !ladder(changed(shade, "glass ? 3u : 2u", "glass ? 2u : 2u"), transmit, clear) &&
                     !ladder(shade, changed(transmit, "rt_clear_lamp_rays(true)", "true"), clear) && !ladder(shade, changed(transmit, "lamp_rays && ray_reach", "ray_reach"), clear) &&
                     !ladder(shade, changed(transmit, "!held && rt_sun_traced()", "rt_sun_traced()"), clear) &&
                     !ladder(shade, transmit, changed(clear, "rt_clear_lamp_rays(glass) ? kRtShadeLightRay : 0u", "kRtShadeLightRay")),
                 "the lamps' rays of the clear layer are its preset's");
    // The air below High: every second froxel casts its rays a frame, the other keeps what the frame before held there, and only where it held something; the history then
    // takes two frames' share at once. The reference casts all. Planted: the half left out with nothing before it; the share of one frame.
    const auto in_turn = [](const std::string& text) {
        return holds(text, "return g_pass.y != 1u ? 2u : 1u;") && holds(text, "#if defined(RT_VOLUME_REFERENCE)\n    return 1u;") &&
               holds(text, "const bool known = volume_before(froxel, kept, kept_lamps);") &&
               holds(text, "if (known && (froxel.x + froxel.y + froxel.z + g_more.y) % turns != 0u) {\n        g_volume[froxel] = kept;\n        g_lights[froxel] = kept_lamps;\n        return;") &&
               holds(text, "0.92f), float(turns) / rt_history_scale())");
    };
    const std::string air = shader("rt_volume.hlsl");
    ok &= expect(in_turn(air) && !in_turn(changed(air, "known && (froxel.x", "(froxel.x")) && !in_turn(changed(air, "float(turns) / rt_history", "1.0f / rt_history")),
                 "rt_volume.hlsl: half of the air's rays below High, and no froxel without light");
    // One neighbour, but in the turn all pixels look at their own kept samples again (rt_reuse_tests.cpp a_light_that_changes); between, the pixel's own is asked
    // for its sight by gi_sure. The neighbour lies where the blue noise says: of a white one's noise twice as much was left after a blur of three pixels.
    // Planted: no neighbour; one in that turn too; never asked; no look; a light drawn by chance taken for a change; a white place.
    const auto asks = [](const std::string& text) {
        return holds(text, "neighbours = (g_more.z >> 16u & 7u) == 7u || again ? 0u : 1u;") && holds(text, "o.sure = own && gi_sure(id.x, id.y, slice_frame, every);") &&
               holds(text, "const float2 u = rt_sample(id, slice_frame, kSampleIndirectNear);") && !holds(text, "rt_random2(") &&
               holds(text, "gi_add(sums, fresh, o, x, n, seed);") && holds(text, "if (r.stands && gi_looks_again(gi_slice())) {") &&
               holds(text, "r.dir = r.again ? normalize(o.r.at - r.x) : r.dir;") && holds(text, "fresh = gi_again(o, fresh, steady, x, n, gi_most(), given);") &&
               holds(text, "steady = shown || whole;") && holds(text, "gi_end(sums, fresh, given, x, n, gi_most(), shown, seed);");
    };
    const auto stands = [](const std::string& text) {
        return holds(text, "fresh.at = gi_sky_at(from, dir, kIndirectReach);") && holds(text, "fresh.at = met == 1u ? gi_sky_at(from, dir, kIndirectReach) : h.at;");
    };
    ok &= expect(stands(indirect) && !stands(changed(indirect, "met == 1u ? gi_sky_at(from, dir, kIndirectReach) : h.at", "h.at")), "a sky sample stands along its own ray, not where the eye's meets the dome");
    ok &= expect(asks(indirect) && !asks(changed(indirect, "|| again ? 0u : 1u;", "|| again ? 0u : 0u;")) && !asks(changed(indirect, "7u || again ?", "7u ?")) &&
                     !asks(changed(indirect, "own && gi_sure(id.x, id.y, slice_frame, every)", "own")) && !asks(changed(indirect, "r.stands && gi_looks_again(gi_slice())", "false")) &&
                     !asks(changed(indirect, "steady = shown || whole;", "")) && !asks(changed(indirect, "rt_sample(id, slice_frame, kSampleIndirectNear)", "rt_random2(seed)")) &&
                     holds(shade, "if (!(rt_lum(light * glint) > 0.0f)) {"),
                 "the bounce's one neighbour and the faint glints stay");
    // A body that moves by itself takes its own samples along and not the floor's beside it; the lamps' light at a hit is shadowed from High up, and what the
    // screen showed there is taken at Medium too. Planted: every neighbour goes along; shadowed at Medium; the screen's light at High alone.
    const auto levels = [](const std::string& text) {
        return holds(text, "const float3 along = own || (was.g == guide.g && was.b == guide.b) ? goes * gi_along(o.r.at, o.at) :") &&
               holds(text, "kRtShadeSunRay | kRtShadeLighting | (mode == kModeHigh ? kRtShadeLightRay : 0u);") &&
               holds(text, "if ((g_pass.z & 2u) != 0u && rt_screen_cache_before(g_guide_before, g_lately_before, h, lately)) {\n                    o = lately;");
    };
    ok &= expect(levels(indirect) && !levels(changed(indirect, "own || (was.g == guide.g && was.b == guide.b) ? goes", "true ? goes")) &&
                     !levels(changed(indirect, "(mode == kModeHigh ? kRtShadeLightRay : 0u)", "kRtShadeLightRay")) &&
                     !levels(changed(indirect, "if ((g_pass.z & 2u) != 0u && rt_screen", "if (mode == kModeHigh && (g_pass.z & 2u) != 0u && rt_screen")),
                 "rt_indirect.hlsl: what stands stays, and what Medium spares is the lamps' shadow rays");
    // Where another denoiser follows, the bounce's reservoir is handed on from another pixel of the same piece of surface (rt_shuffled), and there alone,
    // where the point stands as where it moves. Planted: from the pixel's own; from any surface; from its own where it stands.
    const auto shuffles = [](const std::string& text) {
        return holds(text, "[branch] if ((g_more.z & 2048u) != 0u) {\n        const int2 beside = ") && holds(text, ", rt_hash(g_more.y)), int2(0, 0), ") &&
               holds(text, "rt_same_piece(dot(rt_unpack_normal(other.a), ") && holds(text, "other.a != 0.0f && other.g == ");
    };
    ok &= expect(shuffles(indirect) && !shuffles(changed(indirect, "(g_more.z & 2048u) != 0u) {\n        const int2 beside", "false) {\n        const int2 beside")) && !shuffles(changed(indirect, "rt_same_piece(dot(", "(0.0f < dot(")) &&
                     !shuffles(changed(indirect, "(g_more.z & 2048u) != 0u) {\n        const int2 beside", "(g_more.z & 2048u) != 0u && !still) {\n        const int2 beside")),
                 "raw signals: the bounce's kept sample is taken over from another pixel of the same piece of surface each frame");
    // The lamps' stays the pixel's own whatever denoiser follows: exchanged, theirs brought nothing in films, and a bright one walks. Planted: one taken from beside.
    const auto own_place = [](const std::string& lamps) {
        return holds(lamps, "float2 from_at = then.was;\n            if (j != 0u) {") && holds(lamps, "const int2 from = int2(floor(from_at));\n            float4 there, theirs;\n            if (!lamp_was_here(then, from, there, theirs)) {") &&
               !holds(lamps, "2048u");
    };
    ok &= expect(own_place(lights) && !own_place(changed(lights, "const int2 from = int2(floor(from_at));", "const int2 from = (g_more.z & 2048u) != 0u ? int2(floor(from_at)) ^ 3 : int2(floor(from_at));")),
                 "a lamp's kept sample is the pixel's own, with Ray Reconstruction too");
    // A lamp's reservoir is taken over from the pixel's own surface alone, by one test and in one place: its item, its plane, its facing, its stuff; by the
    // own point, the one beside it and the pixel the checkerboard leaves out. Planted: each of the four not asked; the pixel left out asks nothing.
    const auto one_surface = [](const std::string& text) {
        const std::string test = body(text, "bool lamp_was_here(LampThen then, int2 from, out float4 there, out float4 kept) {");
        const std::size_t first = text.find("g_reservoirs_before.Load("), left_out = text.find("if (!second && lamps_left_out(");
        return holds(test, "there.g != then.guide.g || there.b != then.guide.b || dot(then.n, rt_unpack_normal(there.a)) < 0.85f ||") && holds(test, "there.r - then.at)) > 0.02f * then.away + 2.0f") &&
               holds(test, "lamp_same_stuff(then.stuff, bits & 255u)") && first != std::string::npos && text.find("g_reservoirs_before.Load(", first + 1u) == std::string::npos &&
               left_out != std::string::npos && text.find("if (lamp_was_here(then, int2(floor(then.was)), there, theirs)) {", left_out) != std::string::npos &&
               holds(text, "if (!lamp_was_here(then, from, there, theirs)) {") && holds(text, "lamp_packed(kept.count, then.stuff)");
    };
    ok &= expect(one_surface(lights) && !one_surface(changed(lights, "there.g != then.guide.g || ", "")) && !one_surface(changed(lights, "dot(then.n, rt_unpack_normal(there.a)) < 0.85f ||", "")) &&
                     !one_surface(changed(lights, "> 0.02f * then.away + 2.0f", "> 1.0e9f")) && !one_surface(changed(lights, "&& lamp_same_stuff(then.stuff, bits & 255u)", "")) &&
                     !one_surface(changed(lights, "if (lamp_was_here(then, int2(floor(then.was)), there, theirs)) {", "{")),
                 "rt_lights.hlsl: a reservoir is taken over from the pixel's own surface alone");
    // A reservoir's sample is weighed from the place it is read from in the next frame, the guide's: by the depth's own the weights fed themselves. Planted: that.
    const auto one_place = [](const std::string& text) {
        return holds(text, "r.x = gi_stands(pixel, r.guide.r);") && holds(text, "o.at = gi_drawn_from(at, was.r, now_from_before);") &&
               holds(text, "return rt_eye_ray(g_ray, float2(pixel) + 0.5f) * away;") && holds(text, "const float moved = gi_jacobian(r.at, r.n, gi_stands(pixel, guide.r), drawn);");
    };
    ok &= expect(one_place(indirect) && !one_place(changed(indirect, "gi_stands(pixel, r.guide.r);\n", "r.s.at;\n")), "rt_indirect.hlsl: a sample is weighed and read from one place");
    // A lamp's light is shown whole where all of them arrive, by the share that arrives; the kept one's where one is hidden (lamp_all_shown). Planted: the kept one's alone.
    const auto all_shown = [](const std::string& text) {
        return holds(text, "lerp(kept.light * kept.weight, all_light * arrives, all_shown)") && holds(text, "lerp(whole * kept.weight, all_shine * (arrives * good), all_shown)") &&
               holds(text, "all_shown = some ? 0.0f : lamp_all_shown(arrives);");
    };
    ok &= expect(all_shown(lights) && !all_shown(changed(lights, "some ? 0.0f : lamp_all_shown(arrives);", "0.0f;")), "rt_lights.hlsl: all the lamps shown where they all arrive");
    // The lamps: where a tile lists many the group's threads sort out those that reach what it shows, in step, before any pixel draws; and each pixel weighs
    // each of those once, by what it shows there, and draws one in the same walk (rt_reuse_tests.cpp has the light it gives). Planted: drawn before the
    // group is done; a short list not marked; from the blue noise's 256 places alone; the weight of one of many.
    const auto weighed = [](const std::string& text) {
        const std::string pass = body(text, "void main(uint3 thread : SV_DispatchThreadID, uint flat : SV_GroupIndex) {"), each = body(text, "void lights_at(uint3 id, out float4 held) {");
        const std::size_t sorted = pass.find("group_lamps(flat, first, across, run.y, run);"), in_step = pass.find("GroupMemoryBarrierWithGroupSync();", sorted), drawn = pass.find("lights_at(");
        const std::size_t shows = each.find("const float mine = lamp_shows(index, s.at, s.smooth_, light, place, slot);"), took = each.find("if (lamp_drawn(mine, sum, u)) {");
        return sorted != std::string::npos && in_step != std::string::npos && drawn != std::string::npos && in_step < drawn && holds(text, "InterlockedOr(s_reach[k >> 5u], 1u << (k & 31u));") &&
               holds(pass, "s_reach[flat] = !crowded && flat == 0u ? (1u << run.y) - 1u : 0u;") && each.find("g_lamp_self = self;") < shows && each.find("g_lamp_on = on;") < shows && shows < took &&
               took != std::string::npos && each.find("lamp_shows(", shows + 60u) == std::string::npos &&
               holds(text, "u = lamp_first(rt_sample(id.xy, s_lamps_frame, kSampleLightTry).x, ") && holds(text, "canon.weight = canon.index != 0xFFFFFFFFu ? sum / canon.shows : 0.0f;");
    };
    ok &= expect(weighed(lights) && !weighed(changed(lights, "? sum / canon.shows : 0.0f;", "? 1.0f : 0.0f;")) && !weighed(changed(lights, "!crowded && flat == 0u ? (1u << run.y) - 1u : 0u", "0u")) &&
                     !weighed(changed(lights, "lamp_first(rt_sample(id.xy, s_lamps_frame, kSampleLightTry).x, rt_hash(seed ^ 0x9E3779B9u))", "rt_sample(id.xy, s_lamps_frame, kSampleLightTry).x")) &&
                     !weighed(changed(lights, "        group_lamps(flat, first, across, run.y, run);\n    }\n    GroupMemoryBarrierWithGroupSync();", "        group_lamps(flat, first, across, run.y, run);\n    }")),
                 "rt_lights.hlsl: every lamp that reaches a pixel is weighed once, by what it shows there");
    // Where a hit stood is found for a thing that moves by itself alone: no reader asks it of a still one (each asks z first, rt_met_moves), whose
    // image a denoiser follows by the ray's length. Planted: found for every hit; a reader that asks no z.
    const auto told = [](const std::string& text) { return holds(text, "if (look_.met && (look_.h.item_flags & kItemDynamic) != 0u) {\n                told = "); };
    ok &= expect(told(mirror) && !told(changed(mirror, "look_.met && (look_.h.item_flags & kItemDynamic) != 0u", "look_.met")), "rt_reflect.hlsl: a hit's place then, of what moves by itself");
    const std::string guides = shader("rt_rr_guides.hlsl");
    const auto by_moves = [](const std::string& text) {
        return holds(text, "lobe.moves = own > 0.0f && rt_met_moves(met.z) ? 1.0f : 0.0f;") && holds(text, "if (same && rt_met_moves(there.z)) {\n                motion += there.xy;");
    };
    ok &= expect(by_moves(guides) && !by_moves(changed(guides, "if (same && rt_met_moves(there.z)) {", "if (same) {")), "rt_rr_guides.hlsl: a still thing's image goes by the ray's length");
    ok &= expect(holds(mirror, "if (bounces && look_.faces == 0u && rt_metal_in_metal(look_.h)) {"), "rt_reflect.hlsl: a metal's own mirror ray in the lobes that show it");
    // It is taken where the frame before showed the hit, by a mirror's ray and by what stands behind water and glass. Planted: this frame's pixel in it.
    const auto then = [](const std::string& text, const char* hit) { return holds(text, (std::string("rt_screen_cache_before(g_guide_before, g_seen_before, ") + hit).c_str()); };
    ok &= expect(then(mirror, "look_.h, known)") && then(transmit, "h, seen)") &&
                     !then(changed(transmit, "rt_screen_cache_before(g_guide_before, g_seen_before, h, seen)", "rt_screen_pixel(g_guide_before, h.at, h.slot, h.ns, p)"), "h, seen)"),
                 "rt_reflect.hlsl, rt_transmit.hlsl: the light a hit had on the screen, where it stood then");
    // What the screen showed at a hit is the lamps' light and the bounce's in one: told apart by the cache's, or a black floor mirrors the lit room as a
    // grey haze. Planted: all of it taken for the bounce.
    const auto apart = [](const std::string& text) { return holds(text, "o = min(o, known);\n                lamps = known - o;") && holds(text, "metal_hit && shown, lamps, seed);"); };
    ok &= expect(apart(mirror) && !apart(changed(mirror, "o = min(o, known);\n                lamps = known - o;", "o = known;")), "rt_reflect.hlsl: a hit's lamps and its bounce told apart");
    // Another denoiser gets no light from over an edge: each raw signal is read through denoise_raw, by item, normal and plane, and each as it was held where it was cast.
    // Planted: a signal read as it is; the normal not asked; the lamps' highlights, and the mirrors' rays, handed on unheld.
    const std::string common = shader("rt_denoise_common.hlsli"), apply = shader("rt_apply.hlsl"), picture = shader("rt_reflect_out.hlsl");
    const auto fed = [](const std::string& body_of, const std::string& mirror_of) {
        return holds(body_of, "denoise_raw(g_indirect, g_guide, pixel, guide, size)") && holds(body_of, "denoise_raw(g_lamps, g_guide, pixel, guide, size)") &&
               holds(mirror_of, "denoise_raw(g_bounce, g_guide, pixel, guide, size)") && holds(mirror_of, "denoise_raw(g_reflect, g_guide, pixel, guide, size)") &&
               holds(mirror_of, "denoise_raw(g_lights_spec, g_guide, pixel, guide, size)") && !holds(body_of, "g_lamps.Load(") && !holds(mirror_of, "g_lights_spec.Load(") &&
               !holds(mirror_of, "g_reflect.Load(");
    };
    const auto surface = [](const std::string& text) {
        return holds(text, "if (!denoise_same_item(guide, theirs)) {\n            continue;") && holds(text, "const float share = facing >= kRtSameFacing && off < 1.0f ? exp(");
    };
    ok &= expect(fed(apply, picture) && !fed(apply, changed(picture, "denoise_raw(g_lights_spec, g_guide, pixel, guide, size)", "g_lights_spec.Load(int3(pixel, 0))")) &&
                     !fed(changed(apply, "denoise_raw(g_lamps, g_guide, pixel, guide, size)", "g_lamps.Load(int3(pixel, 0))"), picture) && surface(common) &&
                     !surface(changed(common, "facing >= kRtSameFacing && off < 1.0f ? exp(", "true ? exp(")),
                 "the raw signals another denoiser reads: of the pixel's own surface");
    const std::string hold = shader("rt_raw_hold.hlsl");
    const auto all_held = [](const std::string& text) {
        return holds(text, "held[kLamps] = held_ray(kLamps, ") && holds(text, "held[kShine] = held_ray(kShine, ") && holds(text, "held[kBounce] = held_ray(kBounce, ") &&
               holds(text, "held[kMirror] = held_ray(kMirror, ") && holds(text, "cast_ ? !tile_steady(middle, signal) && rt_ray_kept(rays, top[kind]) < 1.0f : ") && !holds(text, "g_material") &&
               holds(text, "return signal == kMirror && (s_facing[at] & kSteady) != 0u;") && holds(text, "steady = rt_met_steady(g_hit_info.Load(at).z);");
    };
    ok &= expect(all_held(hold) && !all_held(changed(hold, "held[kShine] = held_ray(kShine, ", "held[kShine] = s_rays[middle][kShine]; none = (")) &&
                     !all_held(changed(hold, "held[kMirror] = held_ray(kMirror, ", "held[kMirror] = s_rays[middle][kMirror]; none = (")),
                 "rt_raw_hold.hlsl: every raw signal's lone rays are held where they were cast, but a steady light in an exact mirror");
    // Which light is steady: the mirror's one way, and none of it a lamp drawn at the hit, there or in the light the screen showed. Planted: what was drawn not told.
    const auto steady = [](const std::string& text) {
        return holds(text, "rt_mirror_steady(roughness, ray.coated, drawn, rt_lum(seen))") && holds(text, "drawn += s_rt_drawn;") && holds(text, "drawn = rt_lum(lamps);");
    };
    ok &= expect(steady(mirror) && !steady(changed(mirror, "drawn += s_rt_drawn;", "")) && holds(shade, "s_rt_drawn = d_known ? 0.0f : rt_lum(d);"),
                 "rt_reflect.hlsl: a lamp drawn at the hit makes a mirror's light no steady one");
    // One ray whole for a pixel with none, and no other asked where it has its own: a mean of those beside it makes a cross of each bright one. Drawn at each pixel
    // for itself: the ray of one side for the whole picture moves half of it by a pixel the same way. Water and glass, whose ways are no lobe's, take the mean.
    // Planted: one draw for all pixels.
    const auto drawn = [](const std::string& text) { return holds(text, "uint seed = rt_hash(uint(pixel.x) + uint(pixel.y) * 8192u + g_more.y * 9781u);"); };
    ok &= expect(holds(common, "[branch] if (word == kNoLight) {\n") && drawn(body(common, "bool denoise_raw_from(")) &&
                     !drawn(changed(common, "rt_hash(uint(pixel.x) + uint(pixel.y) * 8192u + g_more.y * 9781u)", "rt_hash(g_more.y)")) &&
                     holds(body(shader("rt_clear_time.hlsl"), "float4 filled("), "return weight > 0.0f ? sum / weight") &&
                     holds(common, "word = held.Load(int3(from, 0));") && !holds(body(common, "uint denoise_raw("), "sum_mean("),
                 "a pixel without a ray takes one about it whole, each its own");
    // What changes by itself is told by the ray that met it, once, where the pixel's ray ends. Planted: what the ray met not told.
    const auto tells = [](const std::string& text) {
        return holds(text, "#define RT_LOOK_CHANGES 1") && holds(text, "bool changes = look_.changes;") && holds(text, "told.z = rt_met_told(told.z > 0.5f, changes, rt_mirror_steady(roughness, ray.coated, drawn, rt_lum(seen)));\n    g_hit_info[px] = rt_finite(told);");
    };
    ok &= expect(tells(mirror) && !tells(changed(mirror, "told.z = rt_met_told(told.z > 0.5f, changes, ", "told.z = rt_met_told(told.z > 0.5f, false, ")) && holds(shade, "l.changes = l.changes || rt_item_changes(read_item);"),
                 "what changes by itself is told");
    const std::string walk = shader("../../src/render/core/rt_walk.cpp");
    ok &= expect(holds(walk, "reflect_halved = rt_half_rays(in.parts, kPartReflect, plan.guides), wide_halved = rt_half_wide_lobes(in.parts, plan.guides);") &&
                     holds(shader("rt_rr_guides.hlsl"), "denoise_raw_from(have, g_guide, int2(id.xy), guide, from)") &&
                     holds(shader("rt_rr_guides.hlsl"), "held = own < 0.0f ? 1.0f : held;"),
                 "the reflections are halved for another denoiser too, and its guides fill what is left out");
    ok &= expect(holds(body(sharc, "void sharc_update("), "met = sharc_first(") && !holds(body(sharc, "void sharc_update("), "rt_closest(") && holds(body(sharc, "bool sharc_first("), "where_ = weight.yz;"),
                 "rt_sharc.hlsl: a path's first surface is the pixel's, no ray");
    // Nor a ray for its sun and its lamps, which the screen's passes found, nor its textures and its closure: it gives nothing back to a cell. The pixel is
    // one the lamps' checkerboard lit. Planted: the first surface lit as the others are; its light asked for on a thing that keeps none.
    const auto starts_lit = [](const std::string& text) {
        const std::string vertex = body(text, "float3 sharc_vertex("), update = body(text, "void sharc_update(");
        const std::size_t ends = vertex.find("if (first) {\n        return none;"), read = vertex.find("rt_hit_surface(");
        return ends != std::string::npos && read != std::string::npos && ends < read && holds(vertex, "[branch] if (!(seen.sun.a > 0.0f)) {") && holds(vertex, "[branch] if (!(seen.lamps.a > 0.0f)) {") &&
               holds(update, "[branch] if (k != 0u || keeps[k]) {") && holds(update, "if (k == 0u) {\n                seen = sharc_seen(int2(g_viewport.xy + pixel));") &&
               holds(update, "own[k] = sharc_vertex(h, k == 0u, seen, seed, a, d);") && holds(update, ".a < 0.0f ? 1u : 0u;\n    const float2 pixel = float2(lit);");
    };
    ok &= expect(starts_lit(sharc) && !starts_lit(changed(sharc, "if (k == 0u) {\n                seen", "if (false) {\n                seen")) && !starts_lit(changed(sharc, "if (k != 0u || keeps[k]) {", "if (true) {")),
                 "rt_sharc.hlsl: a path's first surface takes the screen's sun and lamps, and is read no further");
    ok &= expect(holds(transmit, "!rt_eye_under() && rt_item_ring(at) != 0u;") && holds(transmit, "if (!open_sheet && !sheet) {\n                    own_met = own_face(") && holds(clear, "g_look_shells = !under_look && (!water || paths.fresnel >= kShellsLeast);") &&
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

// The reference's sun on a thin sheet is the sun pass's (rt_reference.hlsl, rt_sun.hlsl): one text says what the sheets over it let by,
// what is thin is the record's word in both, and a leaf card's ray starts as far out. By a full shade behind the first petal, by the
// draw's word alone and from the card itself, the truth every preset is held against had a flower bed darker than its petals make it.
bool the_reference_has_the_suns_sheets() {
    const std::string sun = shader("rt_sun.hlsl"), reference = shader("rt_reference.hlsl"), sheets = shader("rt_sheets.hlsli");
    bool ok = expect(holds(body(sheets, "float through_sheets("), "share *= sheet_share(next);") && !holds(sun, "float through_sheets(") &&
                         !holds(reference, "float through_sheets("),
                     "rt_sheets.hlsli: the sheets' share is written once");
    ok &= expect(holds(sun, "through_sheets(from, toward, occluder, met,") && holds(reference, "thin ? through_sheets(start, toward, occluder, met, own) : 0.0f"),
                 "the sun pass and the reference take it");
    ok &= expect(holds(reference, "rt_sun_mask(lit), !thin, own, met)"), "the reference's ray for a sheet meets the nearest first: the sheets are walked from there");
    ok &= expect(holds(reference, "const bool thin = rt_item_thin(at, item_flags);") && holds(shader("rt_surface.hlsl"), "(rt_item_thin(at, w0.y) ? kSurfaceTwoSided : 0u)") &&
                     holds(sun, "a.thin = (flags & kSurfaceTwoSided) != 0u;"),
                 "what is thin is the record's word in both");
    ok &= expect(holds(reference, "const float clear = thin && (item_flags & kItemAlphaTested) != 0u ? kCardClear : 0.0f;") &&
                     holds(sun, "const bool clump = a.through > 0.0f || clear > 0.0f;"),
                 "a leaf card's ray starts as far out in both");
    return ok;
}

// A being's own glow stands at its body's middle (RtLamp::own_body) and lights none of its parts: a pixel the eye sees, a hit of any
// ray, the world cache and the reference all name the body's slot in the one form emitter_light knows it by. By none at a hit, a
// Luma's arm in a mirror, and what light it sent on, was lit from inside: 700 candela at half a metre, seven times white.
bool a_beings_glow_lights_none_of_it() {
    const std::string common = shader("rt_common.hlsli"), shade = shader("rt_shade.hlsli"), paths = shader("rt_reference_paths.hlsli");
    bool ok = expect(holds(body(common, "float3 emitter_light(uint emitter"),
                           "slot == (self & ~kSelfOnlyOwnBody) && ((self & kSelfOnlyOwnBody) == 0u || own_body)"),
                     "rt_common.hlsli: a slot marked kSelfOnlyOwnBody takes its lamps but the one inside its body");
    ok &= expect(holds(body(shade, "uint rt_hit_self(RtHit h)"), "h.glow_body ? h.slot : h.slot | kSelfOnlyOwnBody"), "rt_shade.hlsli: a hit names its slot so");
    ok &= expect(holds(body(paths, "uint ref_self("), "!= 0u ? slot : slot | kSelfOnlyOwnBody") && holds(shader("rt_lights.hlsl"), "s.slot | kSelfOnlyOwnBody"),
                 "the reference's pixel and the lamps' pixel name it so");
    // Every hit by that one function: nowhere else is a slot chosen by whether the hit glows.
    std::size_t chosen = 0u;
    for (const auto& file : std::filesystem::directory_iterator(g_root + "/runtime/shaders/rt")) {
        const std::string text = shader(file.path().filename().string().c_str());
        for (std::size_t at = text.find("glow_body ? "); at != std::string::npos; at = text.find("glow_body ? ", at + 1u)) {
            ++chosen;
        }
    }
    return ok & expect(chosen == 1u, "a hit's own lamps are named by rt_hit_self alone");
}

// The sky's mean is a number of the stage: counted about its one axis, in the world, so the same directions of the sky are asked every frame. Planted:
// about the player's up, as it was; about the axis taken for one of the eye's space, by which the directions turn with the camera.
bool the_skys_mean_is_the_stages() {
    const std::string text = shader("rt_shade.hlsli");
    const std::string as_it_is = "rt_eye_dir(rt_cosine(normalize(g_sky_axis.xyz), u))";
    const auto planted = [&](const char* fault) {
        const std::size_t at = text.find(as_it_is);
        return at == std::string::npos ? text : text.substr(0u, at) + fault + text.substr(at + as_it_is.size());
    };
    const auto still = [&](const std::string& of) {
        const std::string count = body(of, "void rt_count_dome_directions(uint2 id) {");
        return holds(count, as_it_is.c_str()) && !holds(count, "g_up");
    };
    return expect(still(text) && !still(planted("rt_cosine(normalize(g_up.xyz), u)")) && !still(planted("rt_cosine(normalize(g_sky_axis.xyz), u)")),
                  "rt_shade.hlsli: the sky's mean is counted about the stage's one axis, in the world");
}

// A pass that counts the sky's mean does so before any of its threads leaves (rt_reference.hlsl): the count is a ray search most threads skip,
// and past an early way out at the picture's edge, which leaves part of a wave, it hung the card on Direct3D 12 in every play whose picture had
// a side that is no whole number of a wave's threads (985x554, 1281x720, 1280x721). Planted: the way out ahead of the count, as it was.
bool the_skys_mean_is_counted_before_a_thread_leaves() {
    const auto first = [](const std::string& text) {
        const std::size_t main = text.find("[numthreads("), count = text.find("rt_count_dome_directions(", main), out = text.find("return;", main);
        return main != std::string::npos && count != std::string::npos && (out == std::string::npos || count < out);
    };
    bool ok = true;
    unsigned counting = 0u;
    for (const auto& file : std::filesystem::directory_iterator(g_root + "/runtime/shaders/rt")) {
        const std::string name = file.path().filename().string();
        if (!name.ends_with(".hlsl")) {
            continue;
        }
        const std::string text = shader(name.c_str());
        if (holds(text, "rt_count_dome_directions(")) {
            ++counting;
            ok &= expect(first(text), (name + ": the sky's mean is counted before a thread leaves").c_str());
        }
    }
    std::string planted = shader("rt_reference.hlsl");
    const std::string mark = "    // The counts only while the host reads them";
    const std::size_t at = planted.find(mark);
    ok &= expect(at != std::string::npos && !first(planted.insert(at == std::string::npos ? 0u : at, "    if (id.x >= 985u) {\n        return;\n    }\n")),
                 "a way out ahead of the count is refused");
    return ok & expect(counting == 3u, "three passes count the sky's mean");
}

// The lines the waves draw of the sun on what stands under water run, and gather several times its light: the sun's pass leaves them out of its
// visibility, which the filters average with where they had been and the composite holds between 0 and 1, and the composite lays them on after,
// whole. Planted: left in the visibility; laid on under the limit; not laid on at all.
bool the_waves_light_is_laid_on_after_the_filters() {
    const std::string sun = shader("rt_sun.hlsl"), apply = shader("rt_apply.hlsl"), common = shader("rt_common.hlsli");
    const auto whole = [](const std::string& from_sun, const std::string& laid, const std::string& walk) {
        const std::size_t even = from_sun.find("g_sun_even = true;"), asked = from_sun.find("tint = let_through_from(");
        const std::size_t held = laid.find("saturate(g_sun_v.Load(pixel).rgb)"), lines = laid.find("[branch] if (rt_eye_under() && any(square > 0.0f)) {\n        square *= sun_lines(");
        return even != std::string::npos && asked != std::string::npos && even < asked && held != std::string::npos && lines != std::string::npos && held < lines &&
               holds(body(walk, "float3 let_through_from("), "if (!g_sun_even && caustic_item != 0xFFFFFFFFu && rt_part(kPartTransmit) >= 2u)") &&
               holds(body(laid, "float3 sun_lines("), "rt_water_nearest(at + normal, toward, kWaterLayer, kRtFarAway,") && holds(body(laid, "float3 sun_lines("), "caustic_there(item, triangle_, where_,");
    };
    const auto planted = [](std::string text, const std::string& from, const std::string& to) {
        const std::size_t at = text.find(from);
        return at == std::string::npos ? std::string() : text.replace(at, from.size(), to);
    };
    const std::string kept_in = planted(sun, "g_sun_even = true;", ""), limited = planted(apply, "square *= sun_lines(", "square *= saturate(sun_lines("), none = planted(apply, "square *= sun_lines(eye_place, smooth_);", "");
    return expect(whole(sun, apply, common), "the waves' lines are laid over the filtered sun") &
           expect(!kept_in.empty() && !whole(kept_in, apply, common), "planted: lines averaged with where they had been are refused") &
           expect(!limited.empty() && !whole(sun, limited, common), "planted: lines cut at the sun's own light are refused") &
           expect(!none.empty() && !whole(sun, none, common), "planted: a bed with no lines is refused");
}

// A look in water that meets nothing is in water without end: the sky is only what it leaves for by another face of the water. By the picture the
// game had drawn there instead, or by a look turned back inside, the night sky under the world stood in the Star Festival's moat in patches.
bool a_miss_in_water_is_deep_water() {
    const std::string walk = shader("rt_transmit.hlsl");
    const auto whole = [](const std::string& text) {
        const std::size_t sheet = text.find("            if (sheet) {\n"), after = text.find("// The step's look: the first step's for a solid thing", sheet);
        const std::string missed = sheet != std::string::npos && after != std::string::npos ? text.substr(sheet, after - sheet) : std::string();
        const std::size_t rail = missed.find("if (ring_on_rail(rt_item_ring(at))) {"), deep = missed.find("                deep = true;\n");
        return rail != std::string::npos && deep != std::string::npos && rail < deep && holds(missed.substr(deep), "break;") && !holds(missed, "own_met") &&
               holds(text, "turned_back = !leaves;") && holds(text, "const float bottomless = deep || (turned_back && open_end) ? 1.0f :") &&
               holds(text, "} else if (!shade && !deep) {") && holds(text, "t = bottomless >= 1.0f ? endless : lerp(through, endless, bottomless);") && !holds(text, "if (!traced) {");
    };
    const auto planted = [&](const std::string& from, const std::string& to) {
        std::string text = walk;
        const std::size_t at = text.find(from);
        return at == std::string::npos ? std::string() : text.replace(at, from.size(), to);
    };
    // A bed that ends stands against no-bed with no border: at the depth where the game's shores end, black rock shows the deep's own light, a lit
    // bed itself; a ball of water's core is no shore. Planted: the bed alone, and the shore's rule on a core.
    const auto deep_over = [](const std::string& text, double through, double endless, double down) {
        const double from = constant(text, "kDeepFrom"), whole_ = constant(text, "kDeepWhole"), a = std::clamp((down - from) / (whole_ - from), 0.0, 1.0);
        return through + (endless - through) * a * a * (3.0 - 2.0 * a) * std::clamp(1.0 - through / endless, 0.0, 1.0);
    };
    const auto no_border = [&](const std::string& text) {
        return holds(text, "const bool ball = !rt_eye_under() && water_ball(rt_item_ring(at));") &&
               holds(text, "if (bed && !rt_eye_under() && !ball) {\n                through = deep_over(through, endless, bed_down);") && deep_over(text, 0.004, 0.2, 1000.0) > 0.19 && deep_over(text, 0.004, 0.2, 60.0) < 0.005 &&
               deep_over(text, 0.35, 0.2, 3400.0) == 0.35;
    };
    const std::string alone = planted("through = deep_over(through, endless, bed_down);", ""), far_down = planted("kDeepWhole = 900.0f", "kDeepWhole = 4000.0f");
    const std::string core_gone = planted(" && !ball) {\n                through", ") {\n                through");
    const std::string left = planted("                deep = true;\n", "                deep = own_met;\n"), through = planted("deep || (turned_back && open_end) ? 1.0f :", "deep ? 1.0f :");
    // Seen from under water the open sky is bent by every wave that is drawn, what stands before it by the calm face. Planted: the sky by the calm face too,
    // and the surface from below was a blurred pane with no wave in it.
    const auto waves_below = [](const std::string& text) {
        return holds(text, "const float3 sky_bent = refract(eye_dir, sun_face, water_ior);") &&
               holds(text, "if (out_ && !k.l.hit && dot(sky_bent, sky_bent) > 0.0f) {\n                met = k.l.added + k.l.tint * rt_sky_picture(sky_bent);");
    };
    const std::string calm = planted("refract(eye_dir, sun_face, water_ior)", "refract(eye_dir, un, water_ior)");
    return expect(waves_below(walk), "the sky from under water runs with the waves") &
           expect(!calm.empty() && !waves_below(calm), "planted: a sky seen through the calm face is refused") &
           expect(whole(walk), "a look in water that meets nothing is deep water, never the sky") &
           expect(!left.empty() && !whole(left), "planted: a miss left to the game's picture is refused") &
           expect(!through.empty() && !whole(through), "planted: a look thrown back inside that sees the sky is refused") &
           expect(no_border(walk), "a dark bed's end is not seen against the deep") &
           expect(!alone.empty() && !no_border(alone) && !far_down.empty() && !no_border(far_down) && !core_gone.empty() && !no_border(core_gone),
                  "planted: a black bed alone, water dark for forty metres, or a ball's core taken for a shore, is refused");
}

int main(int argc, char** argv) {
    if (argc > 1) {
        g_root = argv[1];
    }
    bool ok = the_world_cache_is_jittered();
    ok &= metal_reflects_metal();
    ok &= the_waves_light_is_laid_on_after_the_filters();
    ok &= a_miss_in_water_is_deep_water();
    ok &= a_look_off_the_waters_underside_meets_no_other_wave();
    ok &= a_look_back_into_a_ball_of_water_ends_at_its_far_side();
    ok &= the_camera_goes_through_a_drawn_sheet_by_halves();
    ok &= each_pixel_is_of_its_own_side_of_the_sea();
    ok &= ray_reconstruction_takes_linear_light();
    ok &= the_facing_limit_is_one_number();
    ok &= the_mirror_copy_is_not_traced();
    ok &= the_air_is_the_one_fog();
    ok &= a_traced_glow_is_light();
    ok &= the_air_lies_before_a_glow();
    ok &= the_mirrors_meet_the_lit_sky();
    ok &= a_gathered_ray_reads_the_skys_picture();
    ok &= a_bounce_reads_the_sun_the_screen_shows();
    ok &= no_ray_looks_for_water_that_is_not_there();
    ok &= a_shadow_ray_ends_by_itself();
    ok &= a_cell_holds_the_direct_light();
    ok &= a_sea_of_lava_gives_bounded_light();
    ok &= no_pass_veils_lava();
    ok &= the_sky_has_no_record();
    ok &= a_gold_collectible_shows_its_own_colour();
    ok &= a_gem_takes_the_light_about_it();
    ok &= a_black_hole_leaves_near_solids_in_place();
    ok &= a_painted_light_shows_itself();
    ok &= a_glow_is_one_number_seen_and_mirrored();
    ok &= a_part_switched_off_is_slate();
    ok &= a_ring_is_never_read_as_the_drawn_mesh();
    ok &= no_ray_starts_past_its_end();
    ok &= transmit_tells_its_pixels_apart_first();
    ok &= the_clear_tiles_are_all_taken();
    ok &= a_look_walks_the_blended_once();
    ok &= the_cooks_cutout_states_answer_first();
    ok &= a_surface_that_fades_is_one_solid_for_both();
    ok &= a_whole_surface_after_the_point_is_drawn_before_it_once();
    ok &= a_gravity_lights_volume_is_no_lamps_beam();
    ok &= a_faint_mirror_over_paint_takes_its_colour();
    ok &= a_solid_drawn_late_hides_the_glass_behind_it();
    ok &= a_goo_is_drawn_by_its_near_side();
    ok &= the_written_shaders_bit_is_asked_for_in_one_place();
    ok &= a_surface_wears_its_paint();
    ok &= maps_are_read_at_their_footprint();
    ok &= an_upscalers_textures_are_read_at_the_shown_size();
    ok &= every_traced_draw_has_its_maps();
    ok &= the_black_holes_program_keeps_its_arithmetic();
    ok &= every_surface_takes_the_sun_it_faces();
    ok &= a_passes_groups_are_its_grids();
    ok &= a_groups_memory_is_small();
    ok &= a_traced_mirror_takes_the_skys_place();
    ok &= a_bending_surface_keeps_its_history();
    ok &= the_seldom_is_built_apart();
    ok &= one_light_stands_for_all();
    ok &= two_steps_soften_as_the_square();
    ok &= the_hot_passes_ask_for_less();
    ok &= a_paths_first_surface_is_the_pixels();
    ok &= a_beings_glow_lights_none_of_it();
    ok &= the_reference_has_the_suns_sheets();
    ok &= the_tracer_filters_no_signal();
    ok &= the_sky_costs_the_denoiser_one_read();
    ok &= a_history_is_as_long_at_any_rate();
    ok &= no_neighbour_stands_in_for_the_pixel();
    ok &= a_highlight_is_no_speck();
    ok &= each_light_is_counted_once();
    ok &= a_checkerboard_reaches_every_pixel();
    ok &= the_lines_loops_end();
    ok &= the_lines_light_and_shine_apart();
    ok &= the_lines_tiles_are_read_once();
    ok &= a_pixels_lines_are_one_threads();
    ok &= the_lines_shine_in_closed_form();
    ok &= the_lines_pixels_take_turns();
    ok &= a_reflections_history_goes_with_its_image();
    ok &= a_silvered_pane_passes_what_it_does_not_mirror();
    ok &= a_beds_fill_is_by_its_linear_colour();
    ok &= every_surfaces_corner_gains_are_applied();
    ok &= a_record_is_read_by_its_own_coordinate();
    ok &= a_beds_rays_leave_by_its_own_normal();
    ok &= the_waters_ray_ends_past_what_is_shown();
    ok &= only_ground_water_hides_whole_is_left_unlit();
    ok &= a_drawn_cell_is_the_smooth_light();
    ok &= a_turned_faces_sun_is_no_sample();
    ok &= the_suns_second_ray_goes_where_rays_part();
    ok &= a_groups_rays_are_each_traced_once();
    ok &= the_suns_answer_is_shared_where_it_is_one();
    ok &= whole_rows_are_read_wide();
    ok &= a_shadow_rays_start_is_the_hosts();
    ok &= a_turned_faces_ray_goes_by_its_body();
    ok &= a_lobes_way_is_drawn_once_for_all();
    ok &= rays_are_cast_apart_from_their_light();
    ok &= two_sun_rays_are_one_whichever_is_first();
    ok &= a_soap_bubble_sends_back_no_more_than_it_meets();
    ok &= a_reliefs_shadow_is_on_its_highlight();
    ok &= a_pools_froth_is_beside_its_mirror();
    ok &= the_seas_light_counts_a_shallows_way();
    ok &= water_from_under_is_hidden_behind_the_drawn();
    ok &= thin_water_keeps_a_slight_cyan();
    ok &= the_composite_draws_no_light_by_chance();
    ok &= every_history_forgets_by_one_rule();
    ok &= a_number_is_told_by_its_bits();
    ok &= the_skys_mean_is_the_stages();
    ok &= the_skys_mean_is_counted_before_a_thread_leaves();
    ok &= the_clear_layer_averages_light();
    ok &= a_dull_mirror_takes_the_skys_light();
    ok &= a_pale_stone_is_tinted_palely();
    ok &= a_deep_stone_is_looked_into();
    ok &= a_glass_rim_goes_by_its_shine();
    if (ok) {
        std::cout << "rt shader rules tests passed\n";
    }
    return ok ? 0 : 1;
}
