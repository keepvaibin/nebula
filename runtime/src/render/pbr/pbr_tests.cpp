// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The shared shading on the CPU, the same text the shaders run:
//   records  the importer's sixteen words and this side's are one (surface_record_golden.txt)
//   V-14     the white furnace over every substance: never more than all the light back, 98 hundredths of it where
//            nothing absorbs, and in a black room nothing; a light painted on top is refused. The importer's census
//            (C-15) sums the same shares (surface_furnace_golden.txt), and the lobes add up to them.
//   V-09     a standard display and an HDR one show the same up to the stage's white, to 4 hundredths of a ten-bit code; a 2.2
//            power left in one chain is refused.
// The section the importer cooks, a stage's one sun and its sky are pbr_pak_tests.cpp's, the exact hit and the relief
// surface_hit_tests.cpp's.
// Run with the folder of the golden files.
#include "pbr_tests.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <cstdio>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "galaxy/render/pbr/display_transform.h"
#include "galaxy/render/pbr/surface_closure.h"
#include "galaxy/render/pbr/surface_decal.h"
#include "galaxy/render/pbr/surface_record.h"
#include "galaxy/render/pbr/shader_words.h"

namespace galaxy::pbr::bubble {
#include "../../../shaders/pbr/bubble_film.hlsli"
}  // namespace galaxy::pbr::bubble
namespace galaxy::pbr::fur {
#include "../../../shaders/rt/rt_fur.hlsli"
}  // namespace galaxy::pbr::fur

using namespace galaxy::pbr;
using namespace pbr_tests;

namespace pbr_tests {

float3 hdr10_display(float3 signal, float paper, double curve) {
    const auto nits = [curve](float v) {
        const double p = std::pow(std::pow(std::fmax(static_cast<double>(v), 0.0), curve), 1.0 / 78.84375);
        return 10000.0 * std::pow(std::fmax(p - 0.8359375, 0.0) / (18.8515625 - 18.6875 * p), 1.0 / 0.1593017578125);
    };
    const double r = nits(signal.x) / paper, g = nits(signal.y) / paper, b = nits(signal.z) / paper;
    return {static_cast<float>(1.6604910021 * r - 0.5876411388 * g - 0.0728498633 * b), static_cast<float>(-0.1245504745 * r + 1.1328998971 * g - 0.0083494226 * b),
            static_cast<float>(-0.0181507634 * r - 0.1005788980 * g + 1.1187296614 * b)};
}

}  // namespace pbr_tests

namespace {

// Every substance's record by name, and the one with every field set.
std::map<std::string, SurfaceRecord> records(const std::string& folder) {
    std::map<std::string, SurfaceRecord> out;
    for (const std::string& line : lines_of(folder + "/surface_record_golden.txt")) {
        const std::size_t tab = line.find('\t');
        std::istringstream words(line.substr(tab + 1));
        words >> std::hex;
        SurfaceRecord r{};
        for (std::uint32_t& w : r.words) {
            words >> w;
        }
        expect(!words.fail(), line.substr(0, tab) + ": sixteen words");
        out[line.substr(0, tab)] = r;
    }
    return out;
}

void the_record_is_the_importers(const std::map<std::string, SurfaceRecord>& golden) {
    expect(golden.size() > 30, "more than thirty substances");
    for (const auto& [name, record] : golden) {
        expect(pack_surface(unpack_surface(record)) == record, name + ": packed again it is the importer's record");
    }
    const SurfaceNumbers s = unpack_surface(golden.at("every field"));
    expect(near(s.gain, {0.4f, -2.0f, 3.6f}, 0.004f) && near(s.base, {0.25f, 1.5f, -0.5f}, 0.004f) && s.vertex_on_map && s.vertex_on_base, "every field: the art's");
    expect(near(s.roughness, 0.3f, 0.002f) && s.metalness == 1.0f && near(s.ior, 1.66f, 0.002f), "every field: the surface's own numbers");
    expect(near(s.f0, {}, 0.0f) && near(s.edge_tint, {0.9f, 0.8f, 0.7f}, 0.002f) && s.f0_from_art, "every field: a metal of its art's colour");
    const SurfaceNumbers gold = unpack_surface(golden.at("gold"));
    expect(gold.f0.x > 0.9f && gold.f0.z < 0.5f && near(gold.base, {}, 0.0f), "gold: a metal's own reflectance");
    // The art as a shader reads it: map x gain + base, each times the vertex colour or not, in sRGB's codes.
    SurfaceNumbers art;
    art.gain = {0.5f, 2.0f, -1.0f};
    art.base = {0.25f, -0.5f, 1.0f};
    art.vertex_on_map = true;
    const float3 half(0.5f, 0.5f, 0.5f);
    expect(near(pbr_art(closure_art(art), half, {0.5f, 1.0f, 1.0f}), {0.375f, 0.5f, 0.5f}, 1e-6f), "the vertex colour on the map alone");
    art.vertex_on_map = false;
    art.vertex_on_base = true;
    expect(near(pbr_art(closure_art(art), half, {0.5f, 1.0f, 0.0f}), {0.375f, 0.5f, 0.0f}, 1e-6f), "on the base alone, and never under black");
    expect(near(closure_surface(art).albedo, pbr_srgb_decode(float3(0.5f, 1.0f, 0.0f)), 1e-6f), "a surface before its maps: both white, past white whole");
    // The strength of its map, in the normal map's word: the importer's words (materials_table.rs holds the same one), whole
    // where nothing is said, and kept when the maps get their slots.
    art.detail = 5.0f / 31.0f;
    const SurfaceRecord faint = pack_surface(art);
    expect(faint.words[13] == 0xD00FFFFFu && pack_surface(s).words[13] == kNoTexture, "a faint map's word");
    expect(near(unpack_surface(with_maps(faint, {1u, 2u, 3u, 4u, 5u})).detail, 5.0f / 31.0f, 1e-6f) && unpack_surface(faint).texture[2] == kNoTexture,
           "its strength stays beside its slot");
    expect(near(s.anisotropy, -0.5f, 0.004f) && near(s.brush, 0.25f, 0.002f) && near(s.coat, 0.8f, 0.002f) && near(s.coat_roughness, 0.2f, 0.002f) &&
               near(s.coat_ior, 1.333f, 0.002f),
           "every field: the coat's");
    expect(near(s.sheen, {0.05f, 0.1f, 0.15f}, 0.001f) && near(s.sheen_roughness, 0.4f, 0.002f) && s.transport == Transport::Medium &&
               near(s.through, {0.85f, 0.45f, 0.05f}, 0.002f) && near(s.thin_spread, 0.9f, 0.002f) && s.depth == 12.5f,
           "every field: what passes");
    expect(near(s.scatter, {8.0f, 5.0f, 2.0f}, 0.02f) && near(s.g, -0.25f, 0.004f) && s.film_nm == 320.5f && near(s.emission, {3000.0f, 900.0f, 40.0f}, 4.0f),
           "every field: the body's and the light's");
    expect(near(s.cavity, 0.75f, 0.002f) && s.cover == Cover::Blend && s.two_sided && s.wet_mask && s.fibre && s.pulse, "every field: the switches");
    expect((s.texture[0] & kNoTexture) == 17u && (s.texture[0] >> 20 & 7u) == 1u && (s.texture[0] >> 23 & 3u) == 1u && s.texture[2] == kNoTexture,
           "every field: the maps");
    expect(s.height_slot == 42u && near(s.height_scale, 4.0f, 0.1f) && near(s.height_mid, 0.5f, 0.01f) && s.height_mode == HeightMode::Parallax,
           "every field: the height map");
    // Its maps' numbers become slots: every other bit of it stays, and a height map past sixteen bits is none.
    const SurfaceRecord placed = with_maps(pack_surface(s), {700u, kNoTexture, 900u, 1u, 43u});
    const SurfaceNumbers p = unpack_surface(placed);
    expect((p.texture[0] & kNoTexture) == 700u && (p.texture[1] & kNoTexture) == kNoTexture && (p.texture[2] & kNoTexture) == 900u &&
               (p.texture[3] & kNoTexture) == 1u && p.height_slot == 43u,
           "a record's maps in their slots");
    std::uint32_t others = 0u;
    for (int k = 0; k < 16; ++k) {
        others |= (placed.words[k] ^ pack_surface(s).words[k]) & ~(k >= 11 && k < 15 ? kNoTexture : k == 15 ? kNoHeight : 0u);
    }
    expect(others == 0u, "and no other bit of it");
    expect(unpack_surface(with_maps(placed, {0u, 0u, 0u, 0u, 0x10005u})).height_slot == kNoHeight, "a height map past its bits is none");
}

// A strong skin, as the game doubles its art: what made Mario's face grey and his coins silver.
void a_colour_past_white_keeps_its_hue() {
    SurfaceNumbers n;
    n.gain = {2.0f, 2.0f, 2.0f};
    n.vertex_on_map = true;
    const PbrArt skin = closure_art(n);
    const float3 texel(0.9f, 0.62f, 0.45f);
    for (const float vertex : {0.2f, 0.5f, 0.75f, 1.0f}) {
        const float3 c = pbr_art(skin, texel, {vertex, vertex, vertex});
        expect(c.x <= 1.0f + 1e-6f && near(c.y / c.x, 0.62f / 0.9f, 1e-4f) && near(c.z / c.x, 0.5f, 1e-4f), "a surface's art past white keeps its hue");
    }
    expect(near(pbr_art_light(skin, texel, {1.0f, 1.0f, 1.0f}), {1.0f, 1.0f, 0.9f}, 1e-6f), "a light's stops a channel at a time");
    expect(near(pbr_within({2.9f, 1.65f, 0.75f}, 0.9f), {0.9f, 0.9f * 1.65f / 2.9f, 0.9f * 0.75f / 2.9f}, 1e-5f), "held whole");
    expect(near(pbr_within({0.4f, -0.1f, 0.2f}, 0.9f), {0.4f, 0.0f, 0.2f}, 0.0f), "under its most as it is, never under black");
}

// Light that wanders inside: it takes no more than came, reddens the shade's edge, and makes none of its own.
// A light straight over a face: its cosine is a hair over 1 in 32 bits, and what the surface sends back is a number, the same as
// a hair to the side. (The sun square over Sweet Sweet's belt turned every level floor black for a frame, and lit the walls.)
void a_light_straight_over_is_a_number(const std::map<std::string, SurfaceRecord>& golden) {
    int seen = 0, broken = 0;
    for (const auto& [name, record] : golden) {
        const PbrSurface s = closure_surface(unpack_surface(record));
        const PbrLook o = pbr_look(s, 0.6f, 0.0f, 1.0e9f);
        const float3 v = {0.8f, 0.0f, 0.6f};
        const float3 beside = pbr_light(s, o, v, {0.0f, 0.0f, 0.9999999f});
        for (const float over : {1.0f, 1.0000001f, 1.0000005f}) {
            const float3 sent = pbr_light(s, o, v, {0.0f, 0.0f, over});
            ++seen;
            broken += near(sent, beside, 1e-3f * (1.0f + beside.x + beside.y + beside.z)) ? 0 : 1;
        }
    }
    expect(seen > 0 && broken == 0, "a light straight over a face gives a number: " + std::to_string(broken) + " of " + std::to_string(seen) + " do not");
}

void light_wanders_in_flesh_and_none_is_made() {
    const float3 skin(0.8f, 0.3f, 0.15f), snow(2.0f, 3.0f, 4.0f), none(0.0f, 0.0f, 0.0f);
    for (const float bend : {0.5f, 4.0f, 20.0f, 1.0e6f}) {
        const float3 wrap = pbr_wrap_of(skin, bend);
        float3 sum(0.0f, 0.0f, 0.0f);
        constexpr int kSteps = 20000;
        for (int i = 0; i < kSteps; ++i) {
            sum = sum + pbr_wrapped(-1.0f + 2.0f * (static_cast<float>(i) + 0.5f) / kSteps, wrap) * (4.0f / kSteps);
        }
        expect(near(sum, {1.0f, 1.0f, 1.0f}, 2e-3f), "the two lobes send back what came, whatever the bend");
    }
    const float3 wrap = pbr_wrap_of(skin, 4.0f), edge = pbr_wrapped(0.0f, wrap);
    expect(edge.x > edge.y && edge.y > edge.z && edge.z > 0.0f, "red wanders farthest round the edge");
    expect(near(pbr_wrapped(-kPbrWrapMost - 1e-4f, pbr_wrap_of(snow, 0.01f)), none, 0.0f), "none past the farthest");
    expect(near(pbr_wrapped(0.7f, none), {0.7f, 0.7f, 0.7f}, 1e-6f), "where none wanders the facing is the facing");
    expect(near(pbr_scattered_shadow(none, skin), none, 0.0f) && near(pbr_scattered_shadow({1.0f, 1.0f, 1.0f}, skin), {1.0f, 1.0f, 1.0f}, 1e-6f), "a whole shadow stays whole");
    const float3 half = pbr_scattered_shadow({0.5f, 0.5f, 0.5f}, skin);
    expect(half.x > half.y && half.y > half.z && half.z > 0.5f, "a shadow's edge is warm on skin");
}

// The raster's enhanced look wraps its lights on skin by the same numbers as the tracer and the physical look.
void the_raster_wraps_as_the_closure(const std::string& folder) {
    std::ifstream file(folder + "/../materials/program_lit.hlsli");
    std::stringstream text;
    text << file.rdbuf();
    const std::string source = text.str();
    const auto number = [&](const std::string& name) {
        const std::size_t at = source.find("static const float " + name + " = ");
        return at == std::string::npos ? -1.0f : std::strtof(source.c_str() + at + name.size() + 22u, nullptr);
    };
    expect(number("kEnhFarShare") == kPbrFarShare && number("kEnhFarWay") == kPbrFarWay && number("kEnhWrapMost") == kPbrWrapMost,
           "program_lit.hlsli's two lobes are surface_closure.hlsli's");
    expect(source.find("static const float kEnhWrapStep = 1.0 / 1024.0;") != std::string::npos, "its wrap's step is the cook's (pbr_pack.rs WRAP_STEPS)");
    expect(source.find("return enh_knee(light);") != std::string::npos && source.find("light = enh_flesh(light);") != std::string::npos,
           "every program's light sum leaves its hue on flesh before its shoulder");
}

// V-14, C-15.
void the_white_furnace(const std::string& folder, const std::map<std::string, SurfaceRecord>& golden) {
    int substances = 0, refused = 0;
    float most = 0.0f, least = 2.0f, apart = 0.0f;
    std::map<std::string, PbrSurface> surfaces;
    for (const auto& [name, record] : golden) {
        if (name == "every field") {
            continue;
        }
        SurfaceNumbers numbers = unpack_surface(record);
        const float art = pbr_srgb_encode1(0.9f);
        numbers.gain = {art, art, art};
        numbers.emission = {};
        const PbrSurface s = closure_surface(unpack_surface(pack_surface(numbers)));
        surfaces[name] = s;
        ++substances;
        const std::optional<std::string> fault = furnace_fault(s);
        expect(!fault, name + " in the white room: " + fault.value_or(""));
        const std::optional<std::string> shows = black_room_fault(s);
        expect(!shows, name + " in the black room: " + shows.value_or(""));
        refused += furnace_fault(s, 0.02f).has_value();
        for (const float nv : {0.02f, 0.2f, 0.5f, 0.9f}) {
            const SurfaceClosure pure(whitened(s), nv, 12.0f);
            most = max(most, most_of(pure.even()));
            least = min(least, least_of(pure.even()));
        }
        // The lobes as lights light them, summed over every direction, are the shares.
        for (int k = 0; k < (s.anisotropy != 0.0f ? 9 : 3); ++k) {
            const float nv = std::array{0.3f, 0.7f, 1.0f}[k % 3];
            const auto turned = static_cast<float>(k / 3 * 45);  // along the brush, between, across
            const SurfaceClosure closure(s, nv, 12.0f, 1e6f, turned * kPbrPi / 180.0f);
            const PbrLook& o = closure.look();
            const float3 lobes = float3(o.coat, o.coat, o.coat) + o.sheen + o.mirror + o.diffuse + o.behind;
            const float3 summed = closure.summed(160);
            const float off = most_of(max(summed - lobes, lobes - summed));
            apart = max(apart, off);
            char text[160];
            std::snprintf(text, sizeof text, "%s at n.v %.1f, %.0f degrees from the brush: its lobes sum to %.4f, its shares to %.4f", name.c_str(), nv, turned, summed.y, lobes.y);
            expect(off < 0.02f, text);
        }
    }
    expect(refused == substances, "planted: two hundredths of white painted on top are refused for every substance");
    std::printf("V-14: %d substances; with nothing that absorbs %.4f to %.4f comes back; a painted floor refused for %d; lobes and shares at most %.4f apart\n",
                substances, least, most, refused, apart);

    // The importer's sums.
    int rows = 0;
    float off = 0.0f;
    for (const std::string& line : lines_of(folder + "/surface_furnace_golden.txt")) {
        std::istringstream in(line);
        std::string name;
        std::getline(in, name, '\t');
        int white = 0;
        float nv = 0.0f, thickness = 0.0f;
        float3 want;
        in >> white >> nv >> thickness >> want.x >> want.y >> want.z;
        expect(!in.fail() && surfaces.count(name) == 1, "surface_furnace_golden.txt: " + line);
        const PbrSurface& s = surfaces[name];
        const float3 got = SurfaceClosure(white != 0 ? whitened(s) : s, nv, thickness).even();
        off = max(off, most_of(max(got - want, want - got)));
        expect(near(got, want, 2e-4f), "the importer's sum: " + line);
        ++rows;
    }
    expect(rows >= 8 * 70, "the importer summed every substance that is drawn");
    std::printf("C-15: %d of the importer's sums, at most %.6f off\n", rows, off);
}

// What the game holds black (the Observatory's locked parts) is black at every look: its record has the index 1 and no paint
// (rt_records.cpp rt_record_program). Every real index mirrors as it did, its edge risen to 1.
void held_black_mirrors_nothing(const std::map<std::string, SurfaceRecord>& golden) {
    const auto felt = golden.find("felt");
    if (felt == golden.end()) {
        return;
    }
    PbrSurface s = closure_surface(unpack_surface(felt->second));
    s.albedo = {0.0f, 0.0f, 0.0f};
    s.sheen = {0.0f, 0.0f, 0.0f};
    s.coat = 0.0f;
    s.metalness = 0.0f;
    float most = 0.0f, planted = 1.0f, edge = 1.0f;
    for (const float rough : {0.1f, 0.4f, 0.8f}) {
        for (const float nv : {0.02f, 0.1f, 0.3f, 0.6f, 1.0f}) {
            s.roughness = rough;
            s.ior = 1.0f;
            const PbrLook held = pbr_look(s, nv, 0.0f, 1e6f);
            most = max(most, held.mirror.x + held.diffuse.x + held.sheen.x + held.coat);
            s.ior = 1.5f;
            const PbrLook paint = pbr_look(s, nv, 0.0f, 1e6f);
            planted = min(planted, paint.mirror.x);
            s.ior = 1.3f;
            edge = min(edge, pbr_look(s, nv, 0.0f, 1e6f).mirror_f90.x);
        }
    }
    std::printf("held black: %.5f of the light at most; as a black paint at least %.4f\n", most, planted);
    expect(most <= 1.0e-4f, "what the game holds black mirrors nothing at any look");
    expect(planted > 0.02f, "planted: with a paint's index it still mirrors");
    expect(edge == 1.0f, "a real index keeps its edge");
}

// Red felt under a violet sky (Mario's cap on the File Select, the Observatory): red as shown, at every look. Felt is
// the record's; `sky` the nebula's light.
void red_felt_stays_red(const std::map<std::string, SurfaceRecord>& golden) {
    const auto felt = golden.find("felt");
    expect(felt != golden.end(), "the golden records hold felt");
    if (felt == golden.end()) {
        return;
    }
    PbrSurface s = closure_surface(unpack_surface(felt->second));
    s.albedo = {0.733f, 0.0122f, 0.0123f};
    PbrSurface undyed = s;
    undyed.albedo = {0.9f, 0.9f, 0.9f};
    float worst = 0.0f, planted = 0.0f;
    for (const float3 sky : {float3(0.10f, 0.08f, 0.30f), float3(0.06f, 0.09f, 0.24f), float3(0.20f, 0.10f, 0.45f)}) {
        for (const float nv : {0.05f, 0.2f, 0.4f, 0.7f, 1.0f}) {
            const PbrLook o = pbr_look(s, nv, 0.0f, 1e6f), white = pbr_look(undyed, nv, 0.0f, 1e6f);
            const auto blue = [&](float3 share) {
                const float3 shown = pbr_srgb_encode(share * sky);
                return shown.z / shown.x;
            };
            worst = max(worst, blue(o.diffuse + o.sheen + o.mirror));
            planted = max(planted, blue(o.diffuse + white.sheen + white.mirror));
        }
    }
    std::printf("red felt under a violet sky: blue at most %.3f of red as shown; planted, a mirror with no hue: %.3f at its edge\n", worst, planted);
    expect(worst <= 0.35f, "red felt is never pink");
    expect(planted > 0.35f, "planted: a mirror and a sheen with no hue turn its edge pink");
}

// Hair's two highlights (surface_closure.hlsli pbr_fibre_tinted): Mario's brown strand under a blue sky in the shade keeps its
// hue where one colourless mirror greyed it (gold6 playtest), and mirrors no more than that mirror did: no light is added.
void brown_hair_stays_brown(const std::map<std::string, SurfaceRecord>& golden) {
    const auto hair = golden.find("hair");
    expect(hair != golden.end(), "the golden records hold hair");
    if (hair == golden.end()) {
        return;
    }
    PbrSurface s = closure_surface(unpack_surface(hair->second));
    expect(s.fibre == 1.0f, "the hair record is a fibre");
    s.albedo = {0.242f, 0.031f, 0.0021f};  // mariohair's brown as the colour view showed it, linear
    PbrSurface plain = s;
    plain.fibre = 0.0f;
    float worst = 0.0f, planted = 1e9f, most_over = -1.0f;
    for (const float3 sky : {float3(0.06f, 0.09f, 0.24f), float3(0.10f, 0.12f, 0.20f)}) {
        for (const float nv : {0.1f, 0.3f, 0.5f, 0.8f, 1.0f}) {
            const PbrLook o = pbr_look(s, nv, 0.0f, 1e6f), was = pbr_look(plain, nv, 0.0f, 1e6f);
            const auto warmth = [&](float3 share) {
                const float3 shown = pbr_srgb_encode(share * sky);
                return shown.x / max(shown.z, 1e-6f);
            };
            planted = min(planted, warmth(was.diffuse + was.sheen + was.mirror));
            worst = max(worst, 1.0f / warmth(o.diffuse + o.sheen + o.mirror));
            const float3 all = o.diffuse + o.sheen + o.mirror, all_was = was.diffuse + was.sheen + was.mirror;
            most_over = max(most_over, max(all.x - all_was.x, max(all.y - all_was.y, all.z - all_was.z)));
        }
    }
    std::printf("brown hair under a blue sky: blue at most %.3f of red as shown (one colourless mirror: red as little as %.3f of blue); most "
                "added %.5f\n", worst, planted, most_over);
    expect(worst < 1.0f / planted, "a strand's second highlight keeps its hue");
    expect(most_over <= 1e-6f, "the tinted highlight adds no light");
}

// V-09: the same art under the same light on a standard display and on an HDR one, as ten-bit codes of both wires. Art
// is sRGB codes; `standard` and `bright` are how each chain decodes it. The largest difference where the scene is no
// brighter than mid grey and holds no light past white in a channel.
struct Apart {
    float srgb = 0.0f, pq = 0.0f;
    int colours = 0;
};
template <class A, class B>
Apart displays_apart(A standard, B bright) {
    Apart out;
    std::vector<float3> art;
    for (int v = 0; v < 256; ++v) {
        const float g = static_cast<float>(v) / 255.0f;
        art.push_back({g, g, g});
    }
    // The calibration page's patches: the ColorChecker's eighteen colours (sRGB codes).
    for (const std::uint32_t c : {0x735244u, 0xC29682u, 0x627A9Du, 0x576C43u, 0x8580B1u, 0x67BDAAu, 0xD67E2Cu, 0x505BA6u, 0xC15A63u, 0x5E3C6Cu, 0x9DBC40u,
                                  0xE0A32Eu, 0x383D96u, 0x469449u, 0xAF363Cu, 0xE7C71Fu, 0xBB5695u, 0x0885A1u}) {
        art.push_back(float3(static_cast<float>(c >> 16 & 255), static_cast<float>(c >> 8 & 255), static_cast<float>(c & 255)) / 255.0f);
    }
    // Every hue at four depths.
    for (int h = 0; h < 48; ++h) {
        const float a = static_cast<float>(h) / 48.0f * 6.0f;
        const auto part = [a](float at) { return saturate(std::fabs(std::fmod(a + at, 6.0f) - 3.0f) - 1.0f); };
        for (const float depth : {0.25f, 0.5f, 0.75f, 1.0f}) {
            art.push_back(lerp(float3(1.0f, 1.0f, 1.0f), float3(part(0.0f), part(4.0f), part(2.0f)), depth) * 0.9f);
        }
    }
    const Display plain{DisplaySignal::Srgb, 100.0f, 100.0f};
    for (const Display hdr : {Display{DisplaySignal::Pq, 100.0f, 400.0f}, Display{DisplaySignal::Pq, 203.0f, 1000.0f}, Display{DisplaySignal::Pq, 300.0f, 4000.0f}}) {
        for (const float light : {1.0f, 0.5f, 0.18f, 0.04f, 0.01f}) {
            for (const float3& a : art) {
                const float3 scene = standard(a) * light;
                if (most_of(scene) > 1.0f) {
                    continue;
                }
                ++out.colours;
                const float3 here = display_signal(scene, plain);
                const float3 wire = display_signal(bright(a) * light, hdr);
                // What the HDR display shows, over its paper white, as the standard display's code.
                const float3 shown = hdr10_display(wire, hdr.paper);
                const float3 there = pbr_encode_sdr(shown);
                out.srgb = max(out.srgb, most_of(max(here - there, there - here)) * 1023.0f);
                // And what the standard display shows as the HDR wire's code.
                const float3 back = pbr_encode_pq(pbr_srgb_decode(here), hdr.paper);
                out.pq = max(out.pq, most_of(max(back - wire, wire - back)) * 1023.0f);
            }
        }
    }
    return out;
}

// A pigmented thin sheet passes light of its own colour (a backlit petal or leaf glows in its art's hue, never grey-white)
// and keeps its colour in front; a clear sheet (a pane: spread 0) passes light as its `through` leaves it, whatever its
// art; neither sends back or passes more than reaches its body.
void a_backlit_sheet_keeps_its_colour(const std::map<std::string, SurfaceRecord>& golden) {
    const auto petal = golden.find("petal"), pane = golden.find("glass-pane");
    expect(petal != golden.end() && pane != golden.end(), "the golden records hold petal and glass-pane");
    if (petal == golden.end() || pane == golden.end()) {
        return;
    }
    const float3 pink{0.9f, 0.3f, 0.5f};
    PbrSurface s = closure_surface(unpack_surface(petal->second));
    s.albedo = pink;
    PbrSurface clear = closure_surface(unpack_surface(pane->second));
    clear.albedo = {0.2f, 0.9f, 0.2f};
    expect(s.transport == kPbrThin && s.thin_spread > 0.0f && clear.transport == kPbrThin && clear.thin_spread == 0.0f,
           "petal a pigmented sheet, glass-pane a clear one");
    // What passes and what comes back meet the same light past the sheet's mirror (`left`, its own per channel): passed
    // through times albedo of it, sent back albedo (1 - through albedo) of it. A pane's straight light is the same whatever
    // its art's colour.
    PbrSurface grey = clear;
    grey.albedo = {0.5f, 0.5f, 0.5f};
    float worst_law = 0.0f, most = 0.0f, pane_off = 0.0f, hue_off = 0.0f;
    for (const float nv : {0.05f, 0.3f, 0.7f, 1.0f}) {
        const PbrLook o = pbr_look(s, nv, 0.0f, 1e6f);
        const float3 passed = o.behind + o.straight;
        // By value: indexing a float3 through &v.x reads past one member, which an optimising clang answers otherwise.
        const auto part = [](const float3& v, int k) { return k == 0 ? v.x : k == 1 ? v.y : v.z; };
        float lit[3];
        for (int k = 0; k < 3; ++k) {
            const float a = part(pink, k), t = part(s.through, k);
            lit[k] = part(o.diffuse, k) / (a * (1.0f - t * a));
            worst_law = max(worst_law, std::fabs(part(passed, k) - lit[k] * t * a) / max(lit[k], 1e-6f));
            most = max(most, (part(o.diffuse, k) + part(passed, k)) / max(lit[k], 1e-6f));
        }
        const float3 left{lit[0], lit[1], lit[2]};
        // Its hue behind: the art's, by the share of light past the mirror (petal's `through` is grey).
        hue_off = max(hue_off, std::fabs(passed.x / left.x / (passed.y / left.y) - pink.x / pink.y) / (pink.x / pink.y));
        const PbrLook c = pbr_look(clear, nv, 0.0f, 1e6f), g = pbr_look(grey, nv, 0.0f, 1e6f);
        pane_off = max(pane_off, most_of(max(c.straight - g.straight, g.straight - c.straight)));
    }
    char text[200];
    std::snprintf(text, sizeof text, "a pigmented sheet passes through x albedo and sends back albedo (1 - through albedo) of the same light (off by "
                                     "%.5f), its hue the art's (%.5f), at most %.4f of it", worst_law, hue_off, most);
    expect(worst_law < 1e-4f && hue_off < 1e-3f && most <= 1.0001f, text);
    expect(pane_off < 1e-6f, "a clear pane's straight light is not of its art's colour: off by " + std::to_string(pane_off));
    std::printf("thin sheets: a backlit petal's light by the law within %.6f, its hue within %.6f, at most %.4f of what passes its mirror; a pane's "
                "straight light by its art within %.7f\n", worst_law, hue_off, most, pane_off);
}

// Paint under lacquer: what it mirrors itself is as faint at a flat look as straight on, since no way in the coat is flatter
// than 42 degrees from straight in, and the coat's own mirror stays as it was. Risen to 1 as in air (coat 0, the fault), a
// painted deck lay white under every low sun, and its bare colour showed only from above.
void lacquered_paint_has_no_glare_of_its_own() {
    PbrSurface s{};
    s.albedo = {0.1f, 0.15f, 0.4f};
    s.roughness = 0.5f;
    s.ior = 1.5f;
    s.coat_ior = 1.5f;
    s.coat_roughness = 0.15f;
    s.edge_tint = {1.0f, 1.0f, 1.0f};
    s.transport = kPbrOpaque;
    const float nv = 0.12f, side = std::sqrt(1.0f - nv * nv);
    const float3 v{side, 0.0f, nv}, l{-side, 0.0f, nv};
    const auto glare = [&](float coat) {
        s.coat = coat;
        return most_of(pbr_light_mirror(s, pbr_look(s, nv, 0.0f, 1e6f), v, l));
    };
    const float bare = glare(0.0f), half = glare(0.5f), whole = glare(1.0f);
    std::printf("paint's own mirror of a low sun: %.4f bare, %.4f under half a coat, %.4f under a whole one\n", bare, half, whole);
    expect(whole < 0.03f * bare && half < bare && half > whole, "paint under a whole coat has no glare of its own at a flat look");
    s.coat = 1.0f;
    const PbrLook flat_ = pbr_look(s, nv, 0.0f, 1e6f), above = pbr_look(s, 1.0f, 0.0f, 1e6f);
    expect(flat_.coat > 5.0f * above.coat, "the coat's own mirror still rises there");
}

// A swamp and a jar of honey drawn opaque are of their art's colour though no model says how thick they are; blended ones keep
// their way through. By the record's own word alone (the fault) the light went straight through a body of no thickness.
void an_opaque_medium_shows_its_colour(const std::string& folder) {
    PbrSurface s{};
    s.albedo = {0.06f, 0.02f, 0.03f};
    s.roughness = 0.08f;
    s.ior = 1.4f;
    s.coat_ior = 1.5f;
    s.edge_tint = {1.0f, 1.0f, 1.0f};
    s.through = {0.4f, 0.5f, 0.3f};
    s.depth = 25.0f;
    s.scatter = {6.0f, 6.0f, 6.0f};
    for (const float nv : {0.1f, 0.5f, 1.0f}) {
        s.transport = kPbrMedium;
        const PbrLook fault = pbr_look(s, nv, 0.0f, 1e6f);
        expect(most_of(fault.diffuse) == 0.0f && fault.straight.x > 0.4f, "a medium of no thickness passes all its light");
        for (const unsigned cover : {0u, 1u}) {
            s.transport = pbr_drawn_transport(kPbrMedium, cover);
            const PbrLook o = pbr_look(s, nv, 0.0f, 1e6f);
            expect(most_of(o.straight + o.behind) == 0.0f && near(o.diffuse, s.albedo * fault.straight, 1e-6f),
                   "drawn opaque, all that enters it comes back by its own colour");
        }
    }
    expect(pbr_drawn_transport(kPbrMedium, 2u) == kPbrMedium && pbr_drawn_transport(kPbrMedium, 3u) == kPbrMedium, "a blended cloud keeps its way through");
    expect(pbr_drawn_transport(kPbrThin, 0u) == kPbrThin && pbr_drawn_transport(kPbrThin, 1u) == kPbrThin && pbr_drawn_transport(kPbrSolid, 0u) == kPbrSolid,
           "a leaf and a glass body too");
    std::string opened;
    for (const std::string& line : lines_of(folder + "/../../../shaders/pbr/surface_record.hlsli")) { opened += line; }
    expect(opened.find("s.transport = pbr_drawn_transport(") != std::string::npos, "a record is opened by it");
}

// ST 2084's code back to cd/m2.
float pq_decode(float code) {
    const float p = std::pow(std::max(code, 0.0f), 1.0f / 78.84375f);
    return 10000.0f * std::pow(std::max(p - 0.8359375f, 0.0f) / (18.8515625f - 18.6875f * p), 1.0f / 0.1593017578125f);
}

void the_displays_agree() {
    const auto srgb = [](float3 c) { return pbr_srgb_decode(c); };
    const auto power = [](float3 c) { return pow(c, float3(2.2f, 2.2f, 2.2f)); };
    const Apart same = displays_apart(srgb, srgb);
    std::printf("V-09: %d colours to white: at most %.4f of a ten-bit sRGB code and %.4f of a ten-bit PQ code apart\n", same.colours, same.srgb, same.pq);
    expect(same.colours > 2000 && same.srgb < 0.04f && same.pq < 0.04f, "a standard and an HDR display show one shade up to the stage's white");
    // ST 2084's own formula, in doubles, at every light a display has.
    double curve = 0.0;
    for (double nits = 0.0; nits <= 10000.0; nits = nits * 1.01 + 0.0001) {
        const double y = std::pow(nits / 10000.0, 0.1593017578125);
        curve = std::fmax(curve, std::fabs(std::pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), 78.84375) - static_cast<double>(pbr_pq_encode1(static_cast<float>(nits)))));
    }
    expect(curve < 1e-6, "the PQ curve is the standard's: " + std::to_string(curve * 1023.0));
    const Apart planted = displays_apart(srgb, power);
    std::printf("V-09 planted: a 2.2 power in one chain: %.2f sRGB codes, %.2f PQ codes\n", planted.srgb, planted.pq);
    expect(planted.srgb >= 1.0f && planted.pq >= 1.0f, "planted: art decoded by a 2.2 power on one side is refused");

    // The curve: colours as they are to its shoulder, white at 235 of 255, never falling, its own peak at last.
    const float white = pbr_srgb_encode1(pbr_shoulder(1.0f, 1.0f)) * 255.0f;
    expect(white > 233.0f && white < 237.0f, "the stage's white shows at 235: " + std::to_string(white));
    float turned = 0.0f, cut = 0.0f;
    for (const float peak : {1.0f, 2.0f, 2.5f, 4.9f, 8.0f, 13.3f}) {
        expect(pbr_shoulder(kPbrShoulder, peak) == kPbrShoulder && pbr_shoulder(0.05f, peak) == 0.05f, "the identity to the shoulder");
        expect(near((pbr_shoulder(kPbrShoulder + 0.001f, peak) - kPbrShoulder) / 0.001f, 1.0f, 0.01f), "it leaves the shoulder with slope 1");
        expect(near((pbr_shoulder(1.004f, peak) - pbr_shoulder(1.0f, peak)) / 0.004f, 0.25f, 0.01f), "one slope at white for every peak");
        expect(pbr_shoulder(kPbrSceneMost, peak) > 0.93f * peak, "six stops over white are near the peak");
        float last = 0.0f;
        for (float x = 0.001f; x < 1000.0f; x *= 1.07f) {
            const float y = pbr_shoulder(x, peak);
            expect(y >= last && y <= peak, "it rises and stays under the peak");
            expect(x > 1.0f || y == pbr_shoulder(x, 1.0f), "up to white every display shows one light");
            if (x < 0.9f * kPbrSceneMost) {
                expect(near(pbr_shoulder_inverse(y, peak), x, 0.002f * x), "and the curve goes back");
            }
            last = y;
        }
        // Fire, a blue crystal, a leaf: their hue stays whatever their light, and only past kPbrBlazing do they pale.
        for (const float3& hue : {float3(1.0f, 0.28f, 0.03f), float3(0.1f, 0.3f, 1.0f), float3(0.2f, 1.0f, 0.1f)}) {
            for (float light = 0.1f; light < 200.0f; light *= 1.5f) {
                const float3 shown = pbr_display(hue * light, peak), back = pbr_display_inverse(shown, peak);
                expect(most_of(shown) <= peak && least_of(shown) >= 0.0f, "a colour stays in the display's box");
                if (light <= kPbrBlazing) {
                    turned = std::max(turned, most_of(max(shown / most_of(shown) - hue, hue - shown / most_of(shown))));
                    const float3 alone = min(hue * light, float3(peak, peak, peak));
                    cut = std::max(cut, most_of(max(alone / most_of(alone) - hue, hue - alone / most_of(alone))));
                }
                if (light < 0.9f * kPbrSceneMost) {
                    expect(near(back, hue * light, 0.01f * light), "a colour goes back to its light");
                }
            }
        }
    }
    expect(turned < 1e-3f, "bright light keeps its hue: " + std::to_string(turned));
    expect(cut > 0.5f, "planted: each channel cut alone at the peak turns fire yellow and is refused");
    for (int v = 0; v < 1024; ++v) {
        const float x = static_cast<float>(v) / 1023.0f;
        expect(near(pbr_srgb_encode1(pbr_srgb_decode1(x)), x, 2e-6f), "sRGB there and back");
        expect(signal_code(x, 10) == static_cast<std::uint32_t>(v), "a code is its own nearest");
        const float nits = pq_decode(x);
        expect(near(pbr_pq_encode1(nits), x, 2e-5f), "PQ there and back");
    }
    expect(near(pbr_pq_encode1(100.0f), 0.508078f, 1e-4f) && near(pbr_pq_encode1(10000.0f), 1.0f, 1e-5f), "PQ's own points (BT.2100)");
    const float3 colour(0.12f, 0.4f, 0.73f);
    std::vector<float3> picture{colour, colour * 4.0f}, out(2);
    const Display tv{DisplaySignal::ScRgb, 200.0f, 800.0f};
    display_picture(picture, tv, out);
    expect(near(out[0], display_signal(colour, tv), 0.0f) && near(tv.headroom(), 4.0f, 0.0f), "a picture is its colours one by one");
}

// Linear Rec.709, 1 = reference white, to ICtCp (ITU-R BT.2100).
float3 to_ictcp(float3 c) {
    const float3 w = pbr_rec709_to_rec2020(c) * 100.0f;  // reference white, cd/m2
    const float l = pbr_pq_encode1(dot(w, float3(1688.0f / 4096.0f, 2146.0f / 4096.0f, 262.0f / 4096.0f)));
    const float m = pbr_pq_encode1(dot(w, float3(683.0f / 4096.0f, 2951.0f / 4096.0f, 462.0f / 4096.0f)));
    const float s = pbr_pq_encode1(dot(w, float3(99.0f / 4096.0f, 309.0f / 4096.0f, 3688.0f / 4096.0f)));
    return float3(0.5f * l + 0.5f * m, (6610.0f * l - 13613.0f * m + 7003.0f * s) / 4096.0f,
                  (17933.0f * l - 17390.0f * m - 543.0f * s) / 4096.0f);
}

// A value as a half float target keeps it (eleven bits), in the range the tests use.
float3 in_half(float3 c) {
    const auto one = [](float v) {
        int e = 0;
        const float m = std::frexp(v, &e);
        return std::ldexp(std::nearbyint(m * 2048.0f), e - 11);
    };
    return {one(c.x), one(c.y), one(c.z)};
}

// The picture through a denoiser that takes light (rt_light_boundary.hlsl): what the raster drew comes back as it was,
// what the tracer lit shows as it does without the denoiser, and a noisy light averages to its own colour.
void a_picture_goes_through_light_unchanged() {
    // The sky and the effects: every code in steps of 5, in both half float images on the way.
    const auto shown = [](float3 light) { return pbr_encode_sdr(pbr_display_2020(light, 1.0f)); };
    float worst = 0.0f, seen = 0.0f, missed = 0.0f;
    double sum = 0.0;
    int count = 0, over_two = 0;
    // How far apart two codes look (ITU-R BT.2124): 1 is the least difference an eye can tell.
    const auto apart = [](float3 a, float3 b) {
        const float3 d = to_ictcp(pbr_srgb_decode(a)) - to_ictcp(pbr_srgb_decode(b));
        return 720.0f * std::sqrt(d.x * d.x + 0.25f * d.y * d.y + d.z * d.z);
    };
    for (int r = 0; r <= 255; r += 5) {
        for (int g = 0; g <= 255; g += 5) {
            for (int b = 0; b <= 255; b += 5, ++count) {
                const float3 code = float3(static_cast<float>(r), static_cast<float>(g), static_cast<float>(b)) * (1.0f / 255.0f);
                const float3 back = shown(in_half(pbr_scene_2020(in_half(code), 1.0f)));
                const float off = std::max({std::fabs(back.x - code.x), std::fabs(back.y - code.y), std::fabs(back.z - code.z)}) * 255.0f;
                worst = std::max(worst, off);
                sum += off;
                over_two += off > 2.0f ? 1 : 0;
                seen = std::max(seen, apart(back, code));
                // Planted: the target's values taken for light, as a frame for Ray Reconstruction once was with its sky.
                const float3 raw = shown(pbr_rec709_to_rec2020(code));
                missed = std::max(missed, std::max({std::fabs(raw.x - code.x), std::fabs(raw.y - code.y), std::fabs(raw.z - code.z)}) * 255.0f);
            }
        }
    }
    std::printf("light boundary: the raster's %d codes back within %.2f of 255 (a full yellow's blue), %.3f on average, %d past 2, at most %.2f of what an eye can tell; planted %.0f\n",
                count, worst, sum / count, over_two, seen, missed);
    expect(seen < 1.0f && sum / count < 0.2 && over_two * 500 < count, "a code the raster drew comes back as it was");
    expect(missed > 40.0f, "planted: the display's values taken for light are refused");
    // A blue glow added over a blue sky passes white in the blue alone: the target's way to light ends it at white (rt_light_boundary.hlsl).
    const float3 held(66.0f / 255.0f, 213.0f / 255.0f, 1.0f);
    expect(near(shown(in_half(pbr_scene_2020(in_half(held), 1.0f))), held, 1.5f / 255.0f), "a glow keeps its colour through light");
    // The tracer's light, by the curve into the target and back.
    worst = 0.0f;
    for (float r = 0.004f; r < 40.0f; r *= 1.9f) {
        for (float g = 0.004f; g < 40.0f; g *= 1.9f) {
            for (float b = 0.004f; b < 40.0f; b *= 1.9f) {
                const float3 plain = pbr_encode_sdr(pbr_display(float3(r, g, b), 1.0f)), back = shown(in_half(pbr_scene_2020(in_half(pbr_encode_open(float3(r, g, b))), 1.0f)));
                worst = std::max({worst, std::fabs(back.x - plain.x) * 255.0f, std::fabs(back.y - plain.y) * 255.0f, std::fabs(back.z - plain.z) * 255.0f});
            }
        }
    }
    std::printf("light boundary: traced light shows within %.2f codes of 255 of its own\n", worst);
    expect(worst < 5.0f, "a traced light shows through the denoiser as without it");
    // One sample in four and one in twenty lit: the mean of the light is the light's, and cut at white first it is not.
    float boxed_worst = 0.0f;
    worst = 0.0f;
    for (const float3 light : {float3(1.0f, 1.0f, 1.0f), float3(0.2f, 0.6f, 0.1f), float3(1.5f, 0.1f, 0.08f), float3(0.1f, 0.3f, 2.5f)}) {
        for (const float part : {0.25f, 0.05f}) {
            const float3 lit = light * (1.0f / part), truth = pbr_encode_sdr(pbr_display(light, 1.0f));
            const auto mean = [&](float3 target) { return shown(pbr_scene_2020(target, 1.0f) * part); };
            const float3 open = mean(in_half(pbr_encode_open(lit))), boxed = shown(pbr_rec709_to_rec2020(min(lit, float3(1.0f, 1.0f, 1.0f))) * part);
            worst = std::max({worst, std::fabs(open.x - truth.x) * 255.0f, std::fabs(open.y - truth.y) * 255.0f, std::fabs(open.z - truth.z) * 255.0f});
            boxed_worst = std::max({boxed_worst, std::fabs(boxed.x - truth.x) * 255.0f, std::fabs(boxed.y - truth.y) * 255.0f, std::fabs(boxed.z - truth.z) * 255.0f});
        }
    }
    std::printf("light boundary: noisy light's mean within %.2f codes of 255 of the light; cut at white first %.0f\n", worst, boxed_worst);
    expect(worst < 1.5f, "noisy light averages to its own colour");
    expect(boxed_worst > 40.0f, "planted: light cut at white before the denoiser is refused");
}

// ---- A print pressed into the ground (W4d, surface_decal_core.hlsli): a box in the eye's space about a place of a level
// floor 50 under the eye, 200 before it, across the eye's x and along its -z, out of the floor along y.
void the_decals() {
    PbrDecal d{};
    d.to_box[0] = {1.0f / 20.0f, 0.0f, 0.0f, 0.0f};
    d.to_box[1] = {0.0f, 0.0f, -1.0f / 25.0f, -200.0f / 25.0f};
    d.to_box[2] = {0.0f, 1.0f / 12.0f, 0.0f, 50.0f / 12.0f};
    d.look = {0.3f, -0.35f, 3.0f, 1.0f};
    PbrDecalSurface s;
    s.albedo = {0.5f, 0.4f, 0.3f};
    s.roughness = 0.8f;
    s.n = {0.0f, 1.0f, 0.0f};
    const auto at = [](float qx, float qy) { return float3(qx * 20.0f, -50.0f, -200.0f - qy * 25.0f); };
    const auto same = [](const PbrDecalSurface& a, const PbrDecalSurface& b) {
        return a.albedo.x == b.albedo.x && a.albedo.y == b.albedo.y && a.albedo.z == b.albedo.z && a.roughness == b.roughness && a.n.x == b.n.x && a.n.y == b.n.y && a.n.z == b.n.z;
    };
    // The toe's middle: the print's floor, level: darker by its share, smoother by its step, its normal the ground's.
    const PbrDecalSurface floor = pbr_decal_apply(d, at(0.0f, 0.34f), s);
    expect(std::fabs(floor.albedo.x - 0.35f) < 1e-5f && std::fabs(floor.albedo.z - 0.21f) < 1e-5f && std::fabs(floor.roughness - 0.45f) < 1e-5f &&
               floor.n.y > 0.9999f,
           "a print's floor is darker and smoother, and level: " + std::to_string(floor.albedo.x) + " " + std::to_string(floor.roughness) + " " + std::to_string(floor.n.y));
    // Its walls lean toward its middle: the toe's right wall to the left, its far wall (the toe's tip) back toward the heel.
    const PbrDecalSurface right = pbr_decal_apply(d, at(0.56f, 0.34f), s), tip = pbr_decal_apply(d, at(0.0f, 0.88f), s);
    const PbrDecalSurface left = pbr_decal_apply(d, at(-0.56f, 0.34f), s);
    expect(right.n.x < -0.2f && left.n.x > 0.2f && std::fabs(right.n.x + left.n.x) < 1e-5f && tip.n.z > 0.2f && std::fabs(dot(right.n, right.n) - 1.0f) < 1e-5f,
           "a print's walls lean toward its middle: " + std::to_string(right.n.x) + " " + std::to_string(left.n.x) + " " + std::to_string(tip.n.z));
    // One sole, whole at its heel's end, its floor standing up a little in the line before the heel.
    const float end = pbr_decal_print(float2(0.0f, -0.7f)), beside = pbr_decal_print(float2(0.9f, -0.75f));
    const float line = pbr_decal_print(float2(0.0f, -0.4f)), floor_ = pbr_decal_print(float2(0.0f, 0.0f));
    expect(end > 0.9f && beside == 0.0f && line > 0.65f && line < 0.75f && floor_ > 0.999f,
           "a whole sole with a line before its heel: " + std::to_string(end) + " " + std::to_string(line) + " " + std::to_string(floor_));
    // What it leaves alone: outside its box, a wall the box reaches over, a print of no strength, one of no look.
    PbrDecalSurface wall = s;
    wall.n = {1.0f, 0.0f, 0.0f};
    PbrDecal faded = d, nothing = d;
    faded.look.w = 0.0f;
    nothing.look = {0.0f, 0.0f, 0.0f, 1.0f};
    expect(same(pbr_decal_apply(d, at(1.2f, 0.34f), s), s) && same(pbr_decal_apply(d, float3(0.0f, -50.0f + 13.0f, -208.5f), s), s) &&
               same(pbr_decal_apply(d, at(0.0f, 0.34f), wall), wall) && same(pbr_decal_apply(faded, at(0.0f, 0.34f), s), s) && same(pbr_decal_apply(nothing, at(0.0f, 0.34f), s), s),
           "a print leaves alone what lies outside its box, a wall it reaches over, and itself when faded or of no look");
    // Ground drawn under the place the game lays the print at (two half depths: Good Egg's bean planet) takes it whole; ground
    // further under than the box reaches does not.
    const PbrDecalSurface under = pbr_decal_apply(d, float3(0.0f, -74.0f, -208.5f), s), deep = pbr_decal_apply(d, float3(0.0f, -100.0f, -208.5f), s);
    expect(std::fabs(under.albedo.x - floor.albedo.x) < 1e-5f && same(deep, s), "a print reaches ground under its place: " + std::to_string(under.albedo.x));
    // Half its strength, half its change; and a melting print fades toward the ground's own.
    PbrDecal half = d;
    half.look.w = 0.5f;
    const PbrDecalSurface halved = pbr_decal_apply(half, at(0.0f, 0.34f), s);
    expect(std::fabs(halved.albedo.x - 0.425f) < 1e-5f && std::fabs(halved.roughness - 0.625f) < 1e-5f, "half a print's strength makes half its change");
    std::printf("the decals: the floor %.3f %.3f, the walls lean %.3f %.3f, the tip %.3f, the heel line %.3f\n", floor.albedo.x, floor.roughness, right.n.x, left.n.x, tip.n.z, line);
}

// Every written site material ends in native_ps (materials/native_material.hlsli): its light reaches a wide target
// unclamped above 1 (FP16 HDR, W4), never below 0, its alpha 0-1. The original look's 8-bit target clamps the rest
// itself, so its pixels are unchanged.
void the_sites_reach_hdr(const std::string& folder) {
    std::ifstream in(folder + "/../materials/native_material.hlsli", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::size_t at = text.find("NativeOut native_ps(NativeVaryings i NATIVE_PS_VIS) {");
    const std::size_t end = at == std::string::npos ? std::string::npos : text.find("\n}", at);
    expect(at != std::string::npos && end != std::string::npos, "native_material.hlsli has its native_ps");
    if (at == std::string::npos || end == std::string::npos) {
        return;
    }
    std::string body;
    for (std::size_t i = at; i < end; ++i) {  // the code alone: comments and spaces out
        if (text.compare(i, 2, "//") == 0) {
            i = text.find('\n', i);
            if (i == std::string::npos || i >= end) {
                break;
            }
            continue;
        }
        if (text[i] != ' ' && text[i] != '\n' && text[i] != '\r') {
            body += text[i];
        }
    }
    expect(body.find("saturate(material_color") == std::string::npos && body.find("saturate(m)") == std::string::npos &&
               body.find("saturate(m.rgb") == std::string::npos && body.find("min(m.rgb") == std::string::npos,
           "the site materials' light is not clamped to 1 (FP16 HDR)");
    expect(body.find("max(m.rgb,0.0)") != std::string::npos, "the site materials' light is held at 0 and above");
    expect(body.find("saturate(m.a)") != std::string::npos, "the site materials' alpha stays 0-1 for its blend");

    // The heat and cold water ripples (frame_ripple.hlsl) bend the frame in two dimensions, the column wave in row units
    // (Hor+): not the console's row shear alone.
    std::ifstream ripple_in(folder + "/../materials/frame_ripple.hlsl", std::ios::binary);
    std::string ripple((std::istreambuf_iterator<char>(ripple_in)), std::istreambuf_iterator<char>());
    std::erase_if(ripple, [](char c) { return c == ' ' || c == '\n' || c == '\r'; });
    expect(ripple.find("constfloat2offset=float2(ripple_wave(row,") != std::string::npos &&
               ripple.find("0.5*ripple_wave(column,") != std::string::npos &&
               ripple.find("constfloat2uv=i.uv[0].xy-offset/float2(material.wave.z,material.wave.y);") != std::string::npos &&
               ripple.find("(material.wave.y/max(material.wave.z,1.0))") != std::string::npos,
           "the ripples bend the frame across and down, the column wave in rows (Hor+)");
}

// A function's code from `start` to its closing brace, comments and spaces out; empty when it is not there.
std::string code_of(const std::string& text, const char* start) {
    const std::size_t at = text.find(start);
    const std::size_t end = at == std::string::npos ? std::string::npos : text.find("\n}", at);
    std::string body;
    if (at == std::string::npos || end == std::string::npos) {
        return body;
    }
    for (std::size_t i = at; i < end; ++i) {
        if (text.compare(i, 2, "//") == 0) {
            i = text.find('\n', i);
            if (i == std::string::npos || i >= end) {
                break;
            }
            continue;
        }
        if (text[i] != ' ' && text[i] != '\n' && text[i] != '\r') {
            body += text[i];
        }
    }
    return body;
}

std::uint64_t fnv1a(const std::string& text) {
    std::uint64_t h = 0xcbf29ce484222325ull;
    for (const char c : text) {
        h = (h ^ static_cast<unsigned char>(c)) * 0x100000001b3ull;
    }
    return h;
}

// Fur (materials/fur.hlsl, W4, its highlight W4d): the enhanced look lights the strands as strands (Kajiya and Kay: the
// sine between strand and light; the highlight the traced fur's lobe, rt_fur.hlsli rt_fur_lobe, at its peak where the half
// vector is square to the strand), behind enh_on(); the original look's channels are byte for byte the code it shipped
// with (their code's FNV-1a), so its pixels are unchanged. The pixel stage is the code it shipped with but for the eye's
// place handed to the fog (the radial fog, store version 64: `native_fog(c, i.pos, i.fog_eye, ...)`). The highlight's
// place and size are measured on the software device (material_shader_tests.cpp test_fur_highlight).
void the_fur_is_lit_as_strands(const std::string& folder) {
    std::ifstream in(folder + "/../materials/fur.hlsl", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::string original = code_of(text, "void fur_light(float3 eye");
    std::string pixel = code_of(text, "float4 material_color(NativeVaryings i) {");
    // A shell held over the traced picture has a colour of its own, and only it (view_flags bit 4): that part out, the
    // pixel stage is the code it shipped with.
    const std::string shown = "native_fog(c,i.pos,i.fog_eye,material.fog,material.fog_color),a);";
    const std::string held = "float4shown=float4(" + shown + "[branch]if((view_flags&16u)!=0u){shown=fur_over_traced(i,t0,t1,a);}returnshown;";
    const std::size_t at = pixel.find(held);
    expect(at != std::string::npos, "the fur over the traced picture takes its own colour only where it is held over it");
    if (at != std::string::npos) {
        pixel.replace(at, held.size(), "returnfloat4(" + shown);
    }
    // 731 and 0x9f164769a8a01f4c since the ambient's AMBIENT_TERM(x), (x) everywhere, left the text (P-368): the same sums.
    expect(original.size() == 731u && fnv1a(original) == 0x9f164769a8a01f4cull, "the original look's fur channels are the code it shipped with");
    expect(pixel.size() == 506u && fnv1a(pixel) == 0x17effc87b3ad065full && pixel.find("native_fog(c,i.pos,i.fog_eye,material.fog,material.fog_color)") != std::string::npos,
           "the fur's pixel stage is the code it shipped with, the radial fog's eye handed in");
    const std::string vertex = code_of(text, "void material_vertex(NativeVertex v, inout NativeVaryings o) {");
    expect(vertex.find("[branch]if(enh_on()){fur_light_strands(v.eye,native_lit_normal(v),v.color0,c0,c1);}else{fur_light(v.eye,native_lit_normal(v),v.color0,c0,c1);}") !=
               std::string::npos,
           "the enhanced look lights the fur as strands, the original as it was");
    const std::string strands = code_of(text, "float3 fur_one_kk(");
    expect(strands.find("constfloatside=saturate(kFurWrap+(1.0-kFurWrap)*dot(nrm,ldir));") != std::string::npos &&
               strands.find("returnlit*sqrt(saturate(1.0-tl*tl))*side;") != std::string::npos &&
               strands.find("returnlit*(rt_fur_lobe(strand,ldir,view)*side);") != std::string::npos && strands.find("tl*tv") == std::string::npos &&
               text.find("#include \"../../../shaders/rt/rt_fur.hlsli\"") != std::string::npos,
           "a strand's light is Kajiya-Kay's: the sine to the light, the highlight the traced fur's half-vector lobe");
}

// The traced picture's fur (shaders/rt/rt_fur.hlsli, W4b): the strands' cover of the eye's view by Beer and Lambert, from
// their tips' share straight above to whole at the silhouette; the sun's share as strands and skin take it, never past
// one, the skin's own n.l where the eye sees skin, the fuzz at a grazing view lit past what the skin alone takes, and the
// dark side keeping a little; the highlight's lobe normalised over every direction, at its peak where the half vector
// is square to the strands (a backlit rim) and none along them. And rt_apply.hlsl lights a furred skin through it.
void the_fur(const std::string& folder) {
    namespace u = galaxy::pbr::fur;
    using galaxy::pbr::float3;
    const float straight = u::rt_fur_cover(1.0f), edge = u::rt_fur_cover(0.02f);
    bool rises = true;
    float last = straight;
    for (int n = 1; n <= 1000; ++n) {
        const float c = u::rt_fur_cover(1.0f - 0.98f * static_cast<float>(n) / 1000.0f);
        rises = rises && c >= last - 1e-7f;
        last = c;
    }
    expect(std::fabs(straight - u::kFurTips) < 1e-6f && edge > 0.99f && rises, "fur: the strands' cover, their tips' share straight above to whole at the edge");
    float most = 0.0f;
    for (int a = 0; a <= 200; ++a) {
        for (int b = 1; b <= 100; ++b) {
            most = std::max(most, u::rt_fur_facing(-1.0f + 2.0f * static_cast<float>(a) / 200.0f, static_cast<float>(b) / 100.0f));
        }
    }
    expect(most <= 1.0f, "fur: the sun's share never past one: " + std::to_string(most));
    const float head_on = u::rt_fur_facing(1.0f, 1.0f), grazing = u::rt_fur_facing(0.1f, 0.05f), dark = u::rt_fur_facing(-0.5f, 1.0f);
    expect(std::fabs(head_on - (1.0f - u::kFurTips)) < 1e-5f, "fur: straight above, the skin between the tips takes the sun by its n.l: " + std::to_string(head_on));
    expect(grazing > 4.0f * 0.1f, "fur: at a grazing view the strands take a grazing sun past the skin: " + std::to_string(grazing));
    expect(dark > 0.0f && dark < 0.1f, "fur: the strands on the dark side keep a little: " + std::to_string(dark));
    // The lobe over every direction of H: sin(T, H)^48 integrated over the sphere.
    double area = 0.0;
    const int rings = 20000;
    for (int k = 0; k < rings; ++k) {
        const double theta = (static_cast<double>(k) + 0.5) * 3.14159265358979 / rings;
        area += std::pow(std::sin(theta), static_cast<double>(u::kFurShine)) * std::sin(theta) * (3.14159265358979 / rings) * 2.0 * 3.14159265358979;
    }
    expect(std::fabs(area - u::kFurLobeArea) < 1e-3, "fur: the highlight's lobe normalised over every direction: " + std::to_string(area));
    const float3 n{0.0f, 0.0f, 1.0f};
    const float rim = u::rt_fur_shine(n, float3(0.995f, 0.0f, -0.0999f), float3(0.995f, 0.0f, 0.0999f));  // H square to the strands
    const float along = u::rt_fur_shine(n, n, n);
    expect(rim > 0.005f && along == 0.0f, "fur: the highlight where the half vector is square to the strands, none along them: " + std::to_string(rim) + ", " + std::to_string(along));
    std::ifstream in(folder + "/../../../shaders/rt/rt_apply.hlsl", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    expect(text.find("#include \"rt_fur.hlsli\"") != std::string::npos && text.find("& kLookFur) != 0u") != std::string::npos &&
              text.find("furred ? shares.diffuse * rt_fur_facing(turned, dot(smooth_, eye_way))") != std::string::npos && text.find("rt_fur_shine(") == std::string::npos,
          "fur: rt_apply.hlsl lights a furred skin as strands, and leaves their highlight to the shells drawn over it");
    // W5 thin-sheet o.behind: a thin sheet's far side takes its own side's light (rt_rear_light: the radiance cache's cell
    // for the far side's normal), never its near side's passed through to itself, on the screen and at a ray's hit.
    {
        std::ifstream shade_in(folder + "/../../../shaders/rt/rt_shade.hlsli", std::ios::binary);
        const std::string shade((std::istreambuf_iterator<char>(shade_in)), std::istreambuf_iterator<char>());
        expect(text.find("pbr_gather(made, shares, around, rear,") != std::string::npos && text.find("pbr_gather(made, shares, around, around,") == std::string::npos &&
                   text.find("#define NEBULA_RT_SHARC 1") != std::string::npos &&
                   shade.find("if (rt_sharc_find(at, -n, seed, found))") != std::string::npos &&
                   shade.find("return pbr_gather(s, look, light, rear, seen, seen, rear, lights);") != std::string::npos &&
                   shade.find("return pbr_gather(s, look, light, light, seen, seen, o, lights);") == std::string::npos,
               "thin sheets: the far side's light (rt_rear_light) behind and straight through, on the screen and at a hit");
    }
    std::printf("fur: cover %.3f straight above, %.4f at the edge; the sun's share %.3f head on, %.3f grazing, %.3f on the dark side; the lobe %.5f of %.4f; a backlit rim's highlight %.4f\n",
                straight, edge, head_on, grazing, dark, area, u::kFurLobeArea, rim);
}

// The drawn bubble's film in the enhanced look (materials/big_bubble.hlsl through shaders/pbr/bubble_film.hlsli, W4b):
// Airy's sum is the sum of every reflection between the film's two faces; a face is Fresnel's; the film's mean is the
// slab's 2R / (1 + R); its colours swing through the bands with its thickness, thinner over the top; the blend never
// lets through more of a colour than the film does. The original look's colour is the code it shipped with.
void the_bubble_film(const std::string& folder) {
    namespace b = galaxy::pbr::bubble;
    // Every reflection between the faces, summed as waves: r into the film, then each way out through the near face
    // after 1, 2, 3... crossings (t t' = 1 - R, r' = -r), each a phase delta behind the one before.
    double worst_series = 0.0;
    for (const double face : {0.02, 0.2, 0.6}) {
        for (int k = 0; k < 64; ++k) {
            const double delta = 2.0 * 3.141592653589793 * k / 64.0;
            const double r = -std::sqrt(face);
            double re = r, im = 0.0;
            double wre = (1.0 - face) * -r, wim = 0.0;  // t t' r' e^{i delta}, then times (r'^2 e^{i delta}) each bounce
            for (int n = 0; n < 400; ++n) {
                const double c = std::cos(delta), s = std::sin(delta);
                const double nre = wre * c - wim * s, nim = wre * s + wim * c;
                re += nre;
                im += nim;
                wre = nre * face;
                wim = nim * face;
            }
            const double sum = re * re + im * im;
            const float swing = static_cast<float>(4.0 * std::sin(0.5 * delta) * std::sin(0.5 * delta));
            const float airy = b::bubble_airy(static_cast<float>(face), galaxy::pbr::float3(swing, swing, swing)).x;
            worst_series = std::max(worst_series, std::fabs(sum - airy));
        }
    }
    expect(worst_series < 2e-4, "the film's reflectance is the sum of every reflection between its faces");
    // Its mean over a whole swing is the slab's (no film absorbs).
    double worst_mean = 0.0;
    for (const float face : {0.02f, 0.1f, 0.5f}) {
        double mean = 0.0;
        for (int k = 0; k < 4096; ++k) {
            const double delta = 2.0 * 3.141592653589793 * (k + 0.5) / 4096.0;
            const float swing = static_cast<float>(4.0 * std::sin(0.5 * delta) * std::sin(0.5 * delta));
            mean += b::bubble_airy(face, galaxy::pbr::float3(swing, swing, swing)).y / 4096.0;
        }
        worst_mean = std::max(worst_mean, std::fabs(mean - 2.0 * face / (1.0 + face)));
    }
    expect(worst_mean < 1e-4, "the film's mean reflectance is the slab's, 2R / (1 + R)");
    // A face is Fresnel's: water's at the normal, all of it at grazing, rising toward the rim.
    const float n = b::kBubbleIor;
    bool rising = true;
    float before = b::bubble_face(1.0f);
    for (int k = 99; k >= 0; --k) {
        const float now = b::bubble_face(static_cast<float>(k) / 100.0f);
        rising = rising && now >= before - 1e-6f;
        before = now;
    }
    expect(std::fabs(b::bubble_face(1.0f) - (n - 1.0f) * (n - 1.0f) / ((n + 1.0f) * (n + 1.0f))) < 1e-6f && std::fabs(b::bubble_face(0.0f) - 1.0f) < 1e-6f && rising,
           "a face reflects by Fresnel's equations: 2% face-on, rising to all of it at the rim");
    // The bands: face-on, through the film's thicknesses, each colour's turn to lead, and strongly coloured.
    int leads = 0, lead_before = -1;
    float most_chroma = 0.0f;
    for (float d = b::kBubbleLeastNm; d <= b::kBubbleMostNm; d += 2.0f) {
        const galaxy::pbr::float3 f = b::bubble_airy(b::bubble_face(1.0f), b::bubble_swing(1.0f, d));
        const float top = std::max(f.x, std::max(f.y, f.z)), low = std::min(f.x, std::min(f.y, f.z));
        const int lead = f.x == top ? 0 : f.y == top ? 1 : 2;
        leads += lead != lead_before ? 1 : 0;
        lead_before = lead;
        most_chroma = std::max(most_chroma, top > 0.0f ? (top - low) / top : 0.0f);
    }
    // The same through the film as the bubble wears it (bubble_film: the swirl and the drain).
    float film_chroma = 0.0f;
    for (int k = 0; k < 400; ++k) {
        const galaxy::pbr::float3 p(static_cast<float>(k % 20) * 37.0f, static_cast<float>(k / 20) * 41.0f, 13.0f);
        const galaxy::pbr::float3 f = b::bubble_film(p, 0.9f, 0.0f, 0.0f);
        const float top = std::max(f.x, std::max(f.y, f.z)), low = std::min(f.x, std::min(f.y, f.z));
        film_chroma = std::max(film_chroma, top > 0.0f ? (top - low) / top : 0.0f);
    }
    expect(leads >= 4 && most_chroma > 0.8f && film_chroma > 0.8f, "the film's colours swing through its bands with its thickness");
    expect(b::bubble_thickness(0.0f, 1.0f) == b::kBubbleFilmNm - b::kBubbleDrainNm && b::bubble_thickness(0.0f, -1.0f) == b::kBubbleFilmNm + b::kBubbleDrainNm &&
               b::bubble_thickness(9.0f, 0.0f) == b::kBubbleMostNm && b::bubble_thickness(-9.0f, 0.0f) == b::kBubbleLeastNm,
           "the film thinner over the top, held to its thicknesses");
    // The blend: one share for every colour, the largest the film sends back; what it lays over is the film's light.
    const galaxy::pbr::float3 film(0.05f, 0.11f, 0.02f), light(0.7f, 1.4f, 3.0f);
    const galaxy::pbr::float4 over = b::bubble_over(film, light);
    expect(std::fabs(over.w - 0.11f) < 1e-6f && std::fabs(over.x * over.w - 0.035f) < 1e-6f && std::fabs(over.y * over.w - 0.154f) < 1e-6f &&
               std::fabs(over.z * over.w - 0.06f) < 1e-6f && b::bubble_over(galaxy::pbr::float3(0.0f, 0.0f, 0.0f), light).w == 0.0f,
           "the bubble's blend: the film's light over the scene, no colour let through past the film's share");
    // The material: the enhanced look's film behind the view's flag, the original look's colour as it shipped.
    std::ifstream in(folder + "/../materials/big_bubble.hlsl", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::string pixel = code_of(text, "float4 material_color(NativeVaryings i) {");
    const std::string enhanced = code_of(text, "float4 bubble_enhanced(NativeVaryings i, float env) {");
    const std::string original = code_of(text, "        const float3 c = saturate(lerp(saturate(rainbow.rgb");
    expect(pixel.find("[branch]if((view_flags&2u)!=0u){result=bubble_enhanced(i,env);}else{constfloat3c=saturate(lerp(saturate(rainbow.rgb") !=
               std::string::npos,
           "the enhanced look draws the bubble's film, the original its painted rainbow");
    expect(enhanced.find("constfloat3film=bubble_film(place,c,dot(n,up_eye),0.0);") != std::string::npos && enhanced.find("bubble_over(film,light)") != std::string::npos,
           "the enhanced bubble is the film's light over the scene");
    // The shipped colour, one exit (c567c12937): the rainbow plus the mix by the environment, then over its colour.
    expect(original.rfind("constfloat3c=saturate(lerp(saturate(rainbow.rgb+material.mix_color.rgb*env),material.over_color.rgb,material.over_color.a));"
                          "result=float4(c,lerp(env,0.875,material.over_color.a));}returnresult;", 0) == 0,
           "the original look's bubble colour is the code it shipped with");
    printf("bubble: Airy's sum against every reflection %.2e off; the mean against the slab's %.2e; %d leads across the bands, chroma %.2f (worn %.2f)\n",
           worst_series, worst_mean, leads, most_chroma, film_chroma);
}

// A highlight widened by its surface's turn (pbr_lit_on) says its two widths by a roughness and an anisotropy past 1 (up to 1 / 0.9,
// in no record: a record's is -1 to 1). pbr_alphas gives the two widths back over the whole of it; held to 1, the planted
// fault, the narrow way is widened.
void a_turned_lobe_keeps_both_widths() {
    float worst = 0.0f, most = 0.0f, planted = 0.0f;
    for (const float rough : {0.0f, 0.03f, 0.1f, 0.3f, 0.6f, 1.0f}) {
        for (const float turn : {0.0f, 1e-6f, 1e-3f, 0.02f, 0.36f, 4.0f}) {
            for (const bool across : {false, true}) {
                PbrSurface s{};
                s.roughness = rough;
                const float2 by = across ? float2(0.0f, turn) : float2(turn, 0.0f);
                const PbrSurface lit = pbr_lit_on(s, 0.0f, by);
                const float even = std::max(rough * rough, kPbrAlphaLeast);
                const auto wide = [&](float t) { return std::min(std::sqrt(even * even + std::min(kPbrTurnShare * t, kPbrTurnMost)), 1.0f); };
                const float2 a = pbr_alphas(lit.roughness, lit.anisotropy), held = pbr_alphas(lit.roughness, std::clamp(lit.anisotropy, -1.0f, 1.0f));
                const float x = wide(by.x), y = wide(by.y);
                worst = std::max({worst, std::fabs(a.x / x - 1.0f), std::fabs(a.y / y - 1.0f)});
                planted = std::max({planted, std::fabs(held.x / x - 1.0f), std::fabs(held.y / y - 1.0f)});
                most = std::max(most, std::fabs(lit.anisotropy));
                expect(std::isfinite(a.x) && std::isfinite(a.y), "a turned lobe's widths are numbers");
            }
        }
    }
    expect(worst < 2e-3f, "a turned lobe gives both its widths back: " + std::to_string(worst));
    expect(most > 1.0f && most < 1.0f / 0.9f && planted > 0.1f, "held to 1 its narrow width would be lost: " + std::to_string(planted));
    std::printf("a turned lobe: widths within %.5f at an anisotropy up to %.4f; held to 1, %.2f off\n", worst, most, planted);
}

}  // namespace

int main(int argc, char** argv) {
    const std::string folder = argc > 1 ? argv[1] : ".";
    static_assert(sizeof(SurfaceRecord) <= 64 && alignof(SurfaceRecord) == 16);
    const std::map<std::string, SurfaceRecord> golden = records(folder);
    if (golden.count("every field") == 1) {
        the_record_is_the_importers(golden);
        the_white_furnace(folder, golden);
    } else {
        expect(false, "surface_record_golden.txt has its records");
    }
    a_colour_past_white_keeps_its_hue();
    a_light_straight_over_is_a_number(golden);
    light_wanders_in_flesh_and_none_is_made();
    the_raster_wraps_as_the_closure(folder);
    red_felt_stays_red(golden);
    held_black_mirrors_nothing(golden);
    lacquered_paint_has_no_glare_of_its_own();
    brown_hair_stays_brown(golden);
    a_backlit_sheet_keeps_its_colour(golden);
    an_opaque_medium_shows_its_colour(folder);
    the_displays_agree();
    a_picture_goes_through_light_unchanged();
    the_cooked_section(folder);
    the_exact_hit();
    lava();
    ice();
    the_decals();
    a_turned_lobe_keeps_both_widths();
    the_sites_reach_hdr(folder);
    the_fur_is_lit_as_strands(folder);
    the_bubble_film(folder);
    the_fur(folder);
    return result();
}
