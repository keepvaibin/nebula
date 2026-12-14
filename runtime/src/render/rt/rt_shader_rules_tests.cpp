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
//   the game's fog over a traced draw is radial (rt_common.hlsli rt_fog_distance).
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
    if (ok) {
        std::cout << "rt shader rules tests passed\n";
    }
    return ok ? 0 : 1;
}
