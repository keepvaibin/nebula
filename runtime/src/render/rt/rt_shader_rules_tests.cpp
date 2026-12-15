// SPDX-License-Identifier: GPL-3.0-only
// The tracer's shader rules that no GPU run is needed to hold, read from the shader sources themselves (the tree's root is
// the argument) and checked by C++ twins of the code that uses them:
//   the world cache's jitter (rt_sharc.hlsli kSharcJitter, used by rt_sharc_key): a point beside a cell's edge
//     reaches both cells over the frames, so the cache's grid does not print as blocks; its normal bins and its
//     coarser-level fallback (never the sky's mean);
//   metal in metal (rt_reflect.hlsl): a mirror ray that meets a smooth metal traces one more mirror ray from it, up to a
//     roughness above zero;
//   the colour Ray Reconstruction takes is linear HDR (rt_tone.hlsli: a raw-signal frame skips the display curve) and
//     its albedo guides are half floats (rt_rr_guides.hlsl);
//   the facing a surface keeps to be the pixel's own (rt_same_surface.hlsli kRtSameFacing) is the host's
//     (rt_denoiser.h);
//   the console's mirror copy is no part of the traced scene (rt_instances.hlsl kPlacedMirrorView);
//   the game's fog over a traced draw is radial (rt_common.hlsli rt_fog_distance);
//   a painted material whose light is painted into its art, and every draw of the sky's dome, shows itself in the
//   real-time surface pass (rt_surface.hlsl rt_shows_itself: item word 15 kLookShowsItself, item flag kItemSky): the
//   title screen's far Earth;
//   a cutout's ray asks the cook's states before its alpha map (rt_common.hlsli cutout_there, E2E P1-4);
//   a map is read at its footprint's level, a secondary hit's with several reads (rt_map_bias, kRtHitTaps, E2E P1-7).
// Each rule fails when its line in the shader is changed (rt_shader_rules planted faults, the W3 report).
#include "galaxy/render/rt/rt_denoiser.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <tuple>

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
    // A twin: a polished saucer (0.1, metal 1) bounces, brushed steel past the limit and a painted wall do not.
    const auto bounces = [&](double r, double m) { return m >= metal && r < rough; };
    ok &= expect(bounces(0.1, 1.0) && !bounces(0.6, 1.0) && !bounces(0.1, 0.0), "which hits bounce");
    return ok;
}

// The colour Ray Reconstruction takes is linear HDR: a frame that hands its signals over raw (bit 11, rt_walk.h
// kRtRawSignals) skips the display curve; the albedo guides are half floats.
bool ray_reconstruction_takes_linear_light() {
    const std::string tone = shader("rt_tone.hlsli");
    bool ok = expect(!tone.empty(), "rt_tone.hlsli is read");
    ok &= expect(constant(tone, "kRtToneRaw") == 2048.0, "kRtToneRaw is the raw-signal bit (2048)");
    const std::string curve = body(tone, "float3 rt_tone(float3 c)");
    const std::size_t test = curve.find("if ((g_more.z & (kRtSceneLinear | kRtToneRaw)) == 0u)");
    ok &= expect(test != std::string::npos, "the display curve runs only where neither linear target nor raw signals");
    // A twin of rt_tone's branch: what a raw-signal frame writes for a light 8 times white.
    const auto toned = [&](std::uint32_t more_z) {
        const bool curve_runs = test != std::string::npos ? (more_z & ((1u << 22u) | 2048u)) == 0u : true;
        return curve_runs ? 8.0 / (1.0 + 8.0) : 8.0;  // any display curve brings it under 1
    };
    ok &= expect(toned(2048u) == 8.0, "a raw-signal frame writes 8x white as 8");
    ok &= expect(toned(0u) < 1.0, "a plain frame shows it under white");
    const std::string guides = shader("rt_rr_guides.hlsl");
    ok &= expect(holds(guides, "RT_FORMAT(rgba16f) RWTexture2D<float4> g_diffuse : register(u0);") &&
                     holds(guides, "RT_FORMAT(rgba16f) RWTexture2D<float4> g_specular : register(u1);"),
                 "the albedo guides are half floats (R6)");
    ok &= expect(!holds(body(guides, "void main(uint3 id"), "rt_tone("), "no guide is tone-mapped");
    ok &= expect(holds(guides, "image_at = hit >= kNoOccluder ? kRrFarImage : hit;"), "a sky miss's image is far off, never motionless (R2)");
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
    ok &= expect(holds(pixel, "w3 = g_items.Load4(at + 48u)"), "w3 is item words 12 to 15");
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
    const std::string_view names[] = {"kSunBothWays", "kRtSceneLinear", "kRtSceneWide", "kRtToneRaw", "kRtCountItems", "kRtFarGlow", "kRtUnderWater", "kRtLandingCue"};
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
    ok &= the_cooks_cutout_states_answer_first();
    ok &= maps_are_read_at_their_footprint();
    ok &= every_surface_takes_the_sun_it_faces();
    if (ok) {
        std::cout << "rt shader rules tests passed\n";
    }
    return ok ? 0 : 1;
}
