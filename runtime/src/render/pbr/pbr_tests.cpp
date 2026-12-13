// SPDX-License-Identifier: GPL-3.0-only
// The shared shading on the CPU, the same text the shaders run:
//   records  the importer's sixteen words and this side's are one (surface_record_golden.txt)
//   V-14     the white furnace over every substance: never more than all the light back, 98 hundredths of it where
//            nothing absorbs; a light painted on top is refused. The importer's census (C-15) sums the same shares
//            (surface_furnace_golden.txt), and the lobes add up to them.
//   V-09     a standard display and an HDR one show the same below mid grey, to a tenth-bit code; a 2.2 power left in
//            one chain is refused.
//   V-10     the bloom keeps the frame's light and grows with its lamp; a hard threshold is refused.
//   records of the sky: celestial_golden.txt, its phases, and the faulty files that must be turned away.
// Run with the folder of the golden files.
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "galaxy/render/pbr/bloom.h"
#include "galaxy/render/pbr/celestial.h"
#include "galaxy/render/pbr/display_transform.h"
#include "galaxy/render/pbr/surface_closure.h"
#include "galaxy/render/pbr/surface_record.h"

using namespace galaxy::pbr;

namespace {

int failures = 0;
int checks = 0;
void expect(bool ok, const std::string& what) {
    ++checks;
    if (!ok) {
        std::printf("FAILED: %s\n", what.c_str());
        ++failures;
    }
}

bool near(float a, float b, float off) { return std::fabs(a - b) <= off; }
bool near(float3 a, float3 b, float off) { return near(a.x, b.x, off) && near(a.y, b.y, off) && near(a.z, b.z, off); }
float most_of(float3 v) { return max(max(v.x, v.y), v.z); }
float least_of(float3 v) { return min(min(v.x, v.y), v.z); }

std::vector<std::string> lines_of(const std::string& path) {
    std::ifstream in(path);
    expect(in.good(), path + " can be read");
    std::vector<std::string> out;
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (!line.empty() && line[0] != '#') {
            out.push_back(line);
        }
    }
    return out;
}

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
    expect(near(s.albedo, {0.1f, 0.5f, 0.9f}, 0.002f) && near(s.roughness, 0.3f, 0.002f) && s.metalness == 1.0f && near(s.ior, 1.66f, 0.002f),
           "every field: the surface's own numbers");
    expect(near(s.f0, {1.0f, 0.78f, 0.34f}, 0.002f) && near(s.edge_tint, {0.9f, 0.8f, 0.7f}, 0.002f) && s.f0_from_art, "every field: the metal's");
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
        numbers.albedo = {0.9f, 0.9f, 0.9f};
        numbers.emission = {};
        const PbrSurface s = closure_surface(unpack_surface(pack_surface(numbers)));
        surfaces[name] = s;
        ++substances;
        const std::optional<std::string> fault = furnace_fault(s);
        expect(!fault, name + " in the white room: " + fault.value_or(""));
        refused += furnace_fault(s, 0.05f).has_value();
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
    expect(refused == substances, "planted: a twentieth of white painted on top is refused for every substance");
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
                if (pbr_pq_decode1(pbr_to_ictcp(scene).x) / kPbrReferenceNits > kPbrMidGrey || most_of(scene) > 1.0f) {
                    continue;
                }
                ++out.colours;
                const float3 here = display_signal(scene, plain);
                const float3 wire = display_signal(bright(a) * light, hdr);
                // What the HDR display shows, over its paper white, as the standard display's code.
                const float3 shown = pbr_rec2020_to_rec709(float3(pbr_pq_decode1(wire.x), pbr_pq_decode1(wire.y), pbr_pq_decode1(wire.z)) / hdr.paper);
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

void the_displays_agree() {
    const auto srgb = [](float3 c) { return pbr_srgb_decode(c); };
    const auto power = [](float3 c) { return pow(c, float3(2.2f, 2.2f, 2.2f)); };
    const Apart same = displays_apart(srgb, srgb);
    std::printf("V-09: %d colours to mid grey: at most %.4f of a ten-bit sRGB code and %.4f of a ten-bit PQ code apart\n", same.colours, same.srgb, same.pq);
    expect(same.colours > 2000 && same.srgb < 1.0f && same.pq < 1.0f, "a standard and an HDR display show one shade below mid grey");
    const Apart planted = displays_apart(srgb, power);
    std::printf("V-09 planted: a 2.2 power in one chain: %.2f sRGB codes, %.2f PQ codes\n", planted.srgb, planted.pq);
    expect(planted.srgb >= 1.0f && planted.pq >= 1.0f, "planted: art decoded by a 2.2 power on one side is refused");

    // The shoulder: the identity to mid grey, slope 1 where it leaves, never falling, the peak at the scene's most.
    for (const float peak : {1.0f, 2.5f, 4.9f, 13.3f}) {
        expect(pbr_shoulder(kPbrMidGrey, peak) == kPbrMidGrey && pbr_shoulder(0.05f, peak) == 0.05f, "the identity to mid grey");
        const float slope = (pbr_shoulder(kPbrMidGrey + 0.001f, peak) - kPbrMidGrey) / 0.001f;
        expect(near(slope, 1.0f, 0.01f), "it leaves mid grey with slope 1");
        expect(near(pbr_shoulder(kPbrSceneMost, peak), peak, 1e-3f * peak) && near(pbr_shoulder(1e6f, peak), peak, 1e-3f * peak), "the peak");
        float last = 0.0f;
        for (float x = 0.001f; x < 100.0f; x *= 1.07f) {
            const float y = pbr_shoulder(x, peak);
            expect(y >= last && y <= peak * 1.0001f, "it rises and stays under the peak");
            last = y;
        }
        // No colour leaves the display's box, and lava keeps its order of channels until it is white.
        for (float light = 0.1f; light < 200.0f; light *= 1.5f) {
            const float3 lava = pbr_display(float3(1.0f, 0.28f, 0.03f) * light, peak);
            expect(most_of(lava) <= peak * 1.0005f && least_of(lava) >= 0.0f && lava.x >= lava.y * 0.999f && lava.y >= lava.z * 0.999f, "lava stays a fire's colour");
        }
    }
    for (int v = 0; v < 1024; ++v) {
        const float x = static_cast<float>(v) / 1023.0f;
        expect(near(pbr_srgb_encode1(pbr_srgb_decode1(x)), x, 2e-6f), "sRGB there and back");
        expect(signal_code(x, 10) == static_cast<std::uint32_t>(v), "a code is its own nearest");
        const float nits = pbr_pq_decode1(x);
        expect(near(pbr_pq_encode1(nits), x, 2e-5f), "PQ there and back");
    }
    expect(near(pbr_pq_encode1(100.0f), 0.508078f, 1e-4f) && near(pbr_pq_encode1(10000.0f), 1.0f, 1e-5f), "PQ's own points (BT.2100)");
    const float3 colour(0.12f, 0.4f, 0.73f);
    expect(near(pbr_from_ictcp(pbr_to_ictcp(colour)), colour, 1e-3f), "ICtCp there and back");
    std::vector<float3> picture{colour, colour * 4.0f}, out(2);
    const Display tv{DisplaySignal::ScRgb, 200.0f, 800.0f};
    display_picture(picture, tv, out);
    expect(near(out[0], display_signal(colour, tv), 0.0f) && near(tv.headroom(), 4.0f, 0.0f), "a picture is its colours one by one");
}

// V-10.
void the_bloom_keeps_the_light() {
    constexpr int kWide = 320, kHigh = 180;
    // A round lamp of so many pixels in a dim frame, its luminance over reference white.
    const auto frame = [](int x0, int y0, float radius, float lamp) {
        BloomPicture p(kWide, kHigh);
        for (int y = 0; y < kHigh; ++y) {
            for (int x = 0; x < kWide; ++x) {
                const auto dx = static_cast<float>(x - x0), dy = static_cast<float>(y - y0);
                p.at(x, y) = dx * dx + dy * dy <= radius * radius ? float3(lamp, 0.8f * lamp, 0.5f * lamp) : float3(0.02f, 0.02f, 0.03f);
            }
        }
        return p;
    };
    const auto lit = [](float3 c) { return pbr_luminance(c); };
    float worst = 0.0f;
    for (const float lamp : {0.5f, 2.0f, 5.0f, 20.0f, 300.0f}) {
        for (const float radius : {0.5f, 1.5f, 5.0f, 20.0f}) {
            const BloomPicture scene = frame(160, 90, radius, lamp);
            const float off = std::fabs(lit(bloom(scene, {}).sum()) / lit(scene.sum()) - 1.0f);
            worst = max(worst, off);
            char text[120];
            std::snprintf(text, sizeof text, "a lamp of %.1f pixels at %.0f cd/m2: the frame's light changes by %.4f", radius, lamp * 100.0f, off);
            expect(off < 0.01f, text);
        }
    }
    // The lamp fades up from nothing to 2,000 cd/m2 in steps of a tenth: the halo 24 pixels off grows with it, each step
    // by no more than the lamp itself.
    const auto halo = [&](float lamp, float threshold) {
        BloomPicture scene = frame(160, 90, 5.0f, lamp);
        if (threshold > 0.0f) {
            for (float3& c : scene.light) {
                c = lit(c) > threshold ? c : float3();
            }
        }
        return lit(bloom(scene, {}).at(184, 90));
    };
    const auto grows = [&](float threshold, float& quickest) {
        const float none = halo(0.02f, threshold);
        bool smooth = true;
        float last = 0.0f;
        quickest = 0.0f;
        for (float lamp = 0.05f; lamp < 20.0f; lamp *= 1.1f) {
            const float now = halo(lamp, threshold) - none;
            if (last > 0.0f) {
                quickest = max(quickest, now / last);
            }
            // The lamp over the frame about it grows by a sixth in the first step, by a tenth in the last.
            smooth = smooth && now > last && (last <= 0.0f ? lamp < 0.06f : now / last < 1.2f);
            last = now;
        }
        return smooth;
    };
    float quickest = 0.0f, planted = 0.0f;
    expect(grows(0.0f, quickest), "the halo grows with its lamp, smoothly");
    expect(!grows(1.0f, planted), "planted: a hard threshold is refused");
    std::printf("V-10: the frame's light changes by at most %.5f; a lamp a tenth brighter has a halo at most %.3f times as bright\n", worst, quickest);
    // An even picture is left as it is.
    BloomPicture even(kWide, kHigh);
    std::fill(even.light.begin(), even.light.end(), float3(0.5f, 0.4f, 3.0f));
    const BloomPicture after = bloom(even, {});
    expect(near(after.at(3, 3), {0.5f, 0.4f, 3.0f}, 1e-4f) && near(after.at(160, 90), {0.5f, 0.4f, 3.0f}, 1e-4f), "an even picture stays as it is");
}

std::vector<std::byte> words_of(const std::string& path) {
    std::vector<std::byte> out;
    for (const std::string& line : lines_of(path)) {
        std::istringstream in(line);
        in >> std::hex;
        for (std::uint32_t w = 0; in >> w;) {
            const auto bytes = std::bit_cast<std::array<std::byte, 4>>(w);
            out.insert(out.end(), bytes.begin(), bytes.end());
        }
    }
    return out;
}

void the_stages_records(const std::string& folder) {
    const std::vector<std::byte> bytes = words_of(folder + "/celestial_golden.txt");
    std::string why;
    const std::optional<CelestialFile> file = CelestialFile::read(bytes, why);
    expect(file.has_value(), "the importer's records are read: " + why);
    if (!file) {
        return;
    }
    expect(file->size() == 2 && file->stage("NoSuchGalaxy") == nullptr, "two stages, and no record for a third");
    const Celestial* orbit = file->stage("OrbitGalaxy");
    const Celestial* room = file->stage("RoomGalaxy");
    expect(orbit != nullptr && room != nullptr, "both by their names");
    if (orbit == nullptr || room == nullptr) {
        return;
    }
    expect(orbit->body_count == 2 && !orbit->interior() && file->sky_name(orbit->sky_radiance) == "orbit" && orbit->sky_scale == 80.0f, "the orbit stage");
    const CelestialBody& sun = orbit->body[0];
    expect(near(sun.toward, {0.0f, 0.5f, -0.8660254f}, 1e-4f) && sun.kind == CelestialKind::Sun && sun.sky_mesh_material == 3 &&
               near(sun.angular_radius, 0.0174533f, 1e-6f) && near(sun.illuminance, {314.0f, 300.0f, 280.0f}, 0.0f),
           "its sun, from the painted one's mesh");
    expect(orbit->body[1].kind == CelestialKind::AuthoredSkySun && orbit->body[1].sky_mesh_material == kNoSkyMesh, "and one the renderer draws");
    // The sky's sun turned with the sky is the light's.
    expect(near(sky_to_stage(*orbit, {0.0f, 0.0f, -1.0f}), sun.toward, 1e-4f), "the disc and the light are one way");
    expect(near(stage_to_sky(*orbit, sun.toward), {0.0f, 0.0f, -1.0f}, 1e-4f), "and back");
    expect(room->interior() && room->body_count == 0 && room->portal_count == 1 && near(room->portal[0].illuminance, {90.0f, 100.0f, 120.0f}, 0.0f) &&
               room->sky_radiance == kNoSky,
           "the room has its window and no sun");

    CelestialState state;
    state.load(*orbit);
    expect(near(state.illuminance(0), {314.0f, 300.0f, 280.0f}, 0.0f) && state.exposure_low() == 60.0f && state.exposure_high() == 120.0f && state.settled(),
           "its own light as it loads");
    expect(!celestial_set_phase(state, 7, 1.0f) && state.settled(), "no phase the table does not list");
    expect(celestial_set_phase(state, 1, 4.0f), "the evening");
    float last = state.illuminance(0).x;
    for (int k = 0; k < 16; ++k) {
        state.advance(0.25f);
        const float now = state.illuminance(0).x;
        expect(now <= last, "it falls without a step back");
        last = now;
    }
    expect(state.settled() && near(state.illuminance(0), {314.0f, 150.0f, 70.0f}, 0.01f) && near(state.sky_scale(), 40.0f, 0.01f) && state.exposure_low() == 30.0f,
           "and is there after its four seconds");
    expect(near(state.record().body[0].toward, sun.toward, 0.0f), "no phase moves the sun");
    expect(celestial_set_phase(state, 0, 0.0f) && near(state.illuminance(0), {314.0f, 300.0f, 280.0f}, 0.0f) && state.illuminance(5).x == 0.0f, "back at once");

    // Faulty files: each turned away whole.
    const auto refused = [&](const char* what, auto&& plant) {
        std::vector<std::byte> bad = bytes;
        plant(bad);
        std::string said;
        expect(!CelestialFile::read(bad, said).has_value() && !said.empty(), std::string("refused: ") + what);
    };
    const auto put = [](std::vector<std::byte>& b, std::size_t at, auto v) { std::memcpy(b.data() + at, &v, sizeof v); };
    const std::size_t first = 16 + 32 * 1 + 32;  // past one sky's name and the first stage's
    refused("cut short", [](auto& b) { b.resize(b.size() - 4); });
    refused("too long", [](auto& b) { b.resize(b.size() + 4); });
    refused("no magic", [&](auto& b) { put(b, 0, 0u); });
    refused("another version", [&](auto& b) { put(b, 4, 2u); });
    refused("more stages than it holds", [&](auto& b) { put(b, 8, 0xFFFFFFFFu); });
    refused("a sun that is no unit vector", [&](auto& b) { put(b, first, 3.0f); });
    refused("a sun that is no number", [&](auto& b) { put(b, first, std::bit_cast<float>(0x7FC00000u)); });
    refused("a sun with no size", [&](auto& b) { put(b, first + 12, 0.0f); });
    refused("an unknown kind", [&](auto& b) { put(b, first + 28, 9u); });
    refused("more bodies than four", [&](auto& b) { put(b, first + offsetof(Celestial, body_count), 5u); });
    refused("no bodies and no room", [&](auto& b) { put(b, first + offsetof(Celestial, body_count), 0u); });
    refused("a sky it does not hold", [&](auto& b) { put(b, first + offsetof(Celestial, sky_radiance), 4u); });
    refused("an exposure the wrong way round", [&](auto& b) { put(b, first + offsetof(Celestial, exposure_low), 500.0f); });
    refused("two stages of one name", [&](auto& b) { std::copy_n(b.begin() + 48, 32, b.begin() + static_cast<std::ptrdiff_t>(48 + 32 + sizeof(Celestial))); });
}

void a_sky_is_read() {
    // The sky of sky_hdr.rs `the_bytes_are_the_renderers`, made here by the same rule: side 8, no stars.
    constexpr std::uint32_t kSide = 8, kTexels = 6 * kSide * kSide, kCells = 6 * 64 * 64;
    std::vector<std::uint32_t> words(8 + kTexels + kTexels / 32 + kCells * 2, 0u);
    const char magic[4] = {'N', 'S', 'K', 'Y'};
    std::memcpy(words.data(), magic, 4);
    words[1] = 1, words[2] = kSide, words[3] = 0;
    for (std::uint32_t n = 0; n < kTexels; ++n) {
        const auto part = [n](std::uint32_t by) { return static_cast<float>(n % by) / static_cast<float>(by); };
        words[8 + n] = record_detail::shared_exponent({part(7), 3.0f * part(5), 0.25f});
        words[8 + kTexels + n / 32] |= static_cast<std::uint32_t>(n % 3 == 0) << n % 32;
    }
    const auto bytes = std::as_bytes(std::span(words));
    std::uint64_t hash = 0xCBF29CE484222325u;
    for (const std::byte b : bytes) {
        hash = (hash ^ std::to_integer<std::uint64_t>(b)) * 0x100000001B3u;
    }
    char text[96];
    std::snprintf(text, sizeof text, "the sky's bytes are the importer's: %016llx", static_cast<unsigned long long>(hash));
    expect(hash == 0x71AA9937BEDED420u, text);
    std::string why;
    const std::optional<SkyCube> sky = SkyCube::read(bytes, why);
    expect(sky.has_value(), "a sky is read: " + why);
    if (sky) {
        expect(sky->side == kSide && sky->light.size() == kTexels && sky->light[9] == words[17] && sky->stars.empty() && sky->cells.size() == kCells, "its parts");
        expect((sky->bodies[0] & 1) == 1 && (sky->bodies[0] & 2) == 0, "its bodies' texels");
    }
    expect(!SkyCube::read(bytes.first(bytes.size() - 4), why).has_value(), "refused: a sky cut short");
    words[8 + kTexels + kTexels / 32 + 5] = 3;
    expect(!SkyCube::read(std::as_bytes(std::span(words)), why).has_value(), "refused: a cell of stars it does not hold");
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
    the_displays_agree();
    the_bloom_keeps_the_light();
    the_stages_records(folder);
    a_sky_is_read();
    std::printf("%d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
