// SPDX-License-Identifier: GPL-3.0-only
// The importer's section as the renderer reads it (pbr_pak_golden.txt, written by crates/nebula-import/src/cook/
// pbr_pack.rs): the same bytes on both sides, every planted fault refused, and no read past the end of a cut one.
// C-14: a stage has one sun, its way is the same for every camera, player and area, and no second one gets in.
#include "pbr_tests.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <cstring>
#include <optional>

#include "galaxy/render/pbr/pbr_pak.h"
#include "galaxy/render/pbr/sky_cube.h"

using namespace galaxy::pbr;

namespace pbr_tests {
namespace {

// Bytes that start at a multiple of sixteen, as a pak's section does.
struct alignas(16) Row {
    std::byte b[16];
};
struct Bytes {
    std::vector<Row> rows;
    std::size_t size = 0;
    explicit Bytes(const std::vector<std::uint32_t>& words) : rows((words.size() * 4 + 15) / 16), size(words.size() * 4) {
        std::memcpy(rows.data(), words.data(), size);
    }
    std::span<const std::byte> span() const { return {reinterpret_cast<const std::byte*>(rows.data()), size}; }
    std::span<const std::byte> first(std::size_t n) const { return span().first(n); }
    std::byte* data() { return reinterpret_cast<std::byte*>(rows.data()); }
};

struct Golden {
    std::vector<std::uint32_t> section, sky;
};
Golden golden_of(const std::string& folder) {
    Golden out;
    std::vector<std::uint32_t>* to = &out.section;
    for (const std::string& line : lines_of(folder + "/pbr_pak_golden.txt")) {
        if (line == "sky") {
            to = &out.sky;
            continue;
        }
        for (std::size_t at = 0; at < line.size();) {
            const std::size_t end = std::min(line.find(' ', at), line.size());
            const std::string pair = line.substr(at, end - at);
            const std::uint64_t both = std::stoull(pair.substr(0, 16), nullptr, 16);
            const std::size_t star = pair.find('*');
            for (int n = star == std::string::npos ? 1 : std::stoi(pair.substr(star + 1)); n > 0; --n) {
                to->push_back(static_cast<std::uint32_t>(both >> 32));
                to->push_back(static_cast<std::uint32_t>(both));
            }
            at = end + 1;
        }
    }
    return out;
}

void put_word(Bytes& b, std::size_t at, std::uint32_t v) { std::memcpy(b.data() + at, &v, 4); }
void put_word(Bytes& b, std::size_t at, float v) { put_word(b, at, std::bit_cast<std::uint32_t>(v)); }
void right_its_sum(Bytes& b) {
    const std::uint64_t sum = pak_sum(b.span().subspan(64));
    std::memcpy(b.data() + 24, &sum, 8);
}

void what_it_holds(const PbrPak& pak) {
    expect(pak.keys().size() == 2 && pak.records().size() == 3 && pak.uses().size() == 3 && pak.maps().size() == 3 && pak.stages().size() == 2 && pak.skies().size() == 1,
           "its tables");
    expect(pak.records_of(0x11).size() == 2 && pak.records_of(0xF000000000000001u).size() == 1 && pak.records_of(0x12).empty(), "records by their signature");
    expect(pak.record_of(5, 0) == 1u && pak.record_of(5, 1) == 2u && pak.record_of(9, 0) == 0u && !pak.record_of(9, 1) && !pak.record_of(6, 0), "a material's record");
    expect(pak.map_of(1, 2) == 1u && pak.map_of(~0ull, 7) == 2u && !pak.map_of(2, 0), "a map's number");
    const SurfaceNumbers rock = unpack_surface(pak.records()[1]), lamp = unpack_surface(pak.records()[2]);
    expect(near(rock.base, {0.1f, 0.0f, -0.2f}, 0.001f) && rock.roughness > 0.7f && near(unpack_surface(pak.records()[0]).roughness, 0.2f, 0.003f), "the rock");
    expect(near(lamp.gain, {2.0f, 1.0f, 0.5f}, 0.002f) && lamp.vertex_on_map && lamp.emission.x > 2990.0f, "the lamp");
    // The maps' numbers become slots, the rest of their words stays.
    const std::array<std::uint32_t, 3> slots{700, kNoTexture, 900};
    const SurfaceRecord of_rock = pak.resolved(1, slots), of_lamp = pak.resolved(2, slots);
    expect((of_rock.words[11] & kNoTexture) == 900 && of_rock.words[11] >> 20 == pak.records()[1].words[11] >> 20, "a map in its slot");
    expect((of_lamp.words[11] & kNoTexture) == 700 && (of_lamp.words[14] & kNoTexture) == 700 && (of_lamp.words[12] & kNoTexture) == kNoTexture, "and none where there is none");
    expect((pak.resolved(1, std::span(slots).first(1)).words[11] & kNoTexture) == kNoTexture, "a map past the slots is none");
}

void the_sky(const PbrPak& pak, const Bytes& stream) {
    std::string why;
    const PakSky& row = pak.skies()[0];
    const std::optional<SkyCube> sky = SkyCube::attach(pak, row, stream.span(), why);
    expect(sky.has_value(), "the sky's texels are its own: " + why);
    if (!sky) {
        return;
    }
    expect(sky->side == 8 && sky->mips.size() == 4 && sky->cells.size() == 6 * 64 * 64 && sky->texels.data() == reinterpret_cast<const std::uint32_t*>(stream.span().data()),
           "read where it lies");
    expect(sky->face(0, 5).size() == 64 && sky->face(3, 5).size() == 1 && sky->face(3, 5).data() == sky->texels.data() + 504 + 5, "a face of a level");
    // The importer's sky: texel n is (n % 7) / 7, 3 (n % 5) / 5, 1/4.
    for (const std::uint32_t n : {0u, 13u, 64u, 200u, 383u}) {
        const SkyPlace place{n / 64, (static_cast<float>(n % 8) + 0.5f) / 8.0f, (static_cast<float>(n % 64 / 8) + 0.5f) / 8.0f};
        const auto part = [n](std::uint32_t by) { return static_cast<float>(n % by) / static_cast<float>(by); };
        expect(near(sky->at(sky_cube_direction(place), 0), {part(7), 3.0f * part(5), 0.25f}, 0.004f), "a texel by its direction");
    }
    // Each level has the light of the one before.
    const auto mean = [&](std::uint32_t level) {
        float3 sum;
        std::uint32_t count = 0;
        for (std::uint32_t f = 0; f < 6; ++f) {
            for (const std::uint32_t w : sky->face(level, f)) {
                sum = sum + record_detail::from_shared_exponent(w);
                ++count;
            }
        }
        return sum / static_cast<float>(count);
    };
    for (std::uint32_t level = 1; level < 4; ++level) {
        expect(near(mean(level), mean(0), 0.12f) && near(mean(level).z, 0.25f, 0.002f), "a level's light is the sky's");
    }
    // Every star is in the cell a shader looks in for it.
    for (const PakStar& s : sky->stars) {
        const PakCell& c = sky->cells[sky_star_cell(s.toward)];
        bool there = false;
        for (std::uint32_t n = c.first; n < c.first + c.count; ++n) {
            there = there || near(sky->stars[n].toward, s.toward, 0.0f);
        }
        expect(there, "a star is in its own cell");
    }
    Bytes bad = stream;
    bad.data()[77] ^= std::byte{4};
    expect(!SkyCube::attach(pak, row, bad.span(), why) && why.find("damaged") != std::string::npos, "refused: a texel changed");
    expect(!SkyCube::attach(pak, row, stream.first(stream.size - 16), why), "refused: a sky cut short");
}

// The directions of the cube and of the tracer's picture, there and back, and the two against the faces D3D and Vulkan
// name; a star's spot and a disc give their light at every size.
void the_skys_arithmetic() {
    const float3 axes[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (std::uint32_t f = 0; f < 6; ++f) {
        expect(near(sky_cube_direction({f, 0.5f, 0.5f}), axes[f], 1e-6f) && near(sky_picture_direction({f, 0.5f, 0.5f}), axes[f], 1e-6f), "a face's middle");
        for (int k = 0; k < 256; ++k) {
            const SkyPlace at{f, (static_cast<float>(k % 16) + 0.5f) / 16.0f, (static_cast<float>(k / 16) + 0.5f) / 16.0f};
            const SkyPlace a = sky_cube_place(sky_cube_direction(at)), b = sky_picture_place(sky_picture_direction(at));
            expect(a.face == f && near(a.u, at.u, 1e-5f) && near(a.v, at.v, 1e-5f), "the cube there and back");
            expect(b.face == f && near(b.u, at.u, 1e-5f) && near(b.v, at.v, 1e-5f), "the picture there and back");
        }
    }
    expect(near(sky_cube_direction({4, 1.0f, 0.5f}), normalize(float3(1, 0, 1)), 1e-6f) && near(sky_cube_direction({2, 0.5f, 1.0f}), normalize(float3(0, 1, 1)), 1e-6f),
           "the faces turned as the cube's are");
    // A star on a grid of pixels of any size, wherever between them it stands: the light of its pixels is its own.
    float worst = 0.0f;
    for (const float pixel : {0.0030f, 0.0010f, 0.0003f}) {
        for (const float at : {0.0f, 0.23f, 0.5f}) {
            float sum = 0.0f;
            for (int y = -4; y <= 4; ++y) {
                for (int x = -4; x <= 4; ++x) {
                    const float dx = (static_cast<float>(x) - at) * pixel, dy = (static_cast<float>(y) - 0.7f * at) * pixel;
                    sum += sky_star_spot(dx * dx + dy * dy, pixel) * pixel * pixel;
                }
            }
            worst = std::fmax(worst, std::fabs(sum - 1.0f));
        }
    }
    expect(worst < 0.03f, "a star gives its own light at every resolution");
    // The disc's radiance over its solid angle, with its darker edge.
    for (const bool limb : {false, true}) {
        constexpr float kRadius = 0.0175f;
        float sum = 0.0f;
        for (int n = 0; n < 4000; ++n) {
            const float off = kRadius * (static_cast<float>(n) + 0.5f) / 4000.0f;
            sum += sky_disc_radiance(off, kRadius, limb) * 2.0f * kPbrPi * off * kRadius / 4000.0f;
        }
        expect(near(sum, 1.0f, 0.002f), "a disc gives its body's light");
    }
    expect(near(sky_disc_cover(0.5f, 0.5f, 0.01f), 0.5f, 1e-5f) && sky_disc_cover(0.48f, 0.5f, 0.01f) == 1.0f && sky_disc_cover(0.52f, 0.5f, 0.01f) == 0.0f, "its rim over a pixel");
    std::printf("the sky: a star's light is at most %.4f off at any size and place\n", worst);
}

// C-14, V-01, V-04: the resolver.
void one_sun(const PbrPak& pak) {
    expect(pak.stage("NoSuchGalaxy") == nullptr, "no stage by a name the pak has not");
    const PakStage* orbit = pak.stage("OrbitGalaxy");
    const PakStage* room = pak.stage("RoomGalaxy");
    expect(orbit != nullptr && room != nullptr, "both stages by their names");
    if (orbit == nullptr || room == nullptr) {
        return;
    }
    const Celestial& c = orbit->celestial;
    expect(c.body_count == 2 && !c.interior() && c.sky_scale == 80.0f && c.sky_radiance == 0 && c.body[0].kind == CelestialKind::Sun && c.body[0].sky_mesh_material == 3 &&
               c.body[1].kind == CelestialKind::PlanetShine,
           "the orbit stage: a sun and a planet's shine");
    expect(near(sky_to_stage(c, {0.0f, 0.0f, -1.0f}), c.body[0].toward, 1e-4f) && near(stage_to_sky(c, c.body[0].toward), {0.0f, 0.0f, -1.0f}, 1e-4f),
           "the painted sun turned with the sky is the light's");
    expect(room->celestial.interior() && room->celestial.portal_count == 1 && room->sky.sun == kNoSun, "the room has its window and no sun");
    expect(orbit->sky.star_density > 0.0f && orbit->sky.star_seed != 0 && orbit->sky.zenith.y > orbit->sky.zenith.x && room->sky.star_density == 0.0f, "a stage's sky in three parts");

    std::string why;
    const std::optional<StageLight> light = StageLight::resolve(c, orbit->sky, why);
    expect(light.has_value(), "the stage's light: " + why);
    if (!light) {
        return;
    }
    const StageLight::Sun& sun = light->sun();
    expect(near(sun.toward, c.body[0].toward, 0.0f) && near(sun.illuminance, {314.0f, 300.0f, 280.0f}, 0.0f) && sun.body == 0, "its sun is the record's");
    const std::optional<StageLight> dark = StageLight::resolve(room->celestial, room->sky, why);
    expect(dark && dark->sun().body == kNoSun && near(dark->sun().illuminance, {}, 0.0f), "a room's is none");

    // A camera that turns all round, up and over, while the player walks through every area: what each pass takes, put
    // back into the stage's space, is one way.
    const auto view_of = [](float yaw, float pitch, float3 (&view)[3]) {
        const float3 ahead(std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch));
        const float3 right(std::cos(yaw), 0.0f, std::sin(yaw));
        view[0] = right;
        view[1] = {right.y * ahead.z - right.z * ahead.y, right.z * ahead.x - right.x * ahead.z, right.x * ahead.y - right.y * ahead.x};
        view[2] = ahead * -1.0f;
    };
    const auto back = [](const float3(&view)[3], float3 eye) { return view[0] * eye.x + view[1] * eye.y + view[2] * eye.z; };
    std::vector<float3> taken, lifted;
    for (int k = 0; k < 360; ++k) {
        float3 view[3];
        view_of(static_cast<float>(k) * kPbrPi / 180.0f, 0.4f * std::sin(static_cast<float>(k) * 0.05f), view);
        const float3 eye = StageLight::to_eye(view, sun.toward);
        taken.push_back(back(view, eye));
        // Planted: the old renderer's lift of the sun by a degree about the camera's own right.
        const float s = std::sin(kPbrPi / 180.0f), o = std::cos(kPbrPi / 180.0f);
        lifted.push_back(back(view, {eye.x, o * eye.y - s * eye.z, s * eye.y + o * eye.z}));
    }
    expect(light->fault(taken) == nullptr, "one way to the sun for every camera");
    expect(light->fault(lifted) != nullptr, "planted: a sun that turns with the camera by a degree is refused");
    float widest = 0.0f;
    for (const float3& v : lifted) {
        widest = std::fmax(widest, std::sqrt(dot(v - sun.toward, v - sun.toward)));
    }
    std::printf("C-14: 360 views, one way to the sun; planted: a lift of %.2f degrees refused\n", widest * 180.0f / kPbrPi);

    // An area asks for a sun of its own, a red one: it gets the tint of its air, within the sky's own colours.
    const AreaLight red{{9.0f, 0.0f, 0.2f}, 50.0f, {0.0f, -1.0f, 0.0f}, {900.0f, 0.0f, 0.0f}};
    const AirGrade inside = light->air(red, 1.0f), edge = light->air(red, 0.5f), outside = light->air(red, 0.0f);
    expect(near(inside.tint, {orbit->sky.air_high.x, orbit->sky.air_low.y, max(orbit->sky.air_low.z, 0.2f)}, 1e-6f) && near(inside.density, orbit->sky.air_density, 1e-6f), "held to the stage's air");
    expect(near(outside.tint, {1.0f, 1.0f, 1.0f}, 0.0f) && outside.density == 1.0f, "outside it nothing");
    expect(edge.tint.x > 1.0f && edge.tint.x < inside.tint.x && near(edge.tint.y, 0.5f * (1.0f + inside.tint.y), 1e-6f), "and softly between");
    expect(near(light->sun().toward, c.body[0].toward, 0.0f) && near(light->sun().illuminance, {314.0f, 300.0f, 280.0f}, 0.0f), "no area moved the sun");
    const float none = std::bit_cast<float>(0x7FC00000u);
    const AirGrade faulty = light->air({{none, 1.0f, 1.0f}, none, {}, {}}, none);
    expect(near(faulty.tint, {1.0f, 1.0f, 1.0f}, 0.0f) && faulty.density == 1.0f, "an area of no numbers asks for nothing");

    // A second sun does not get in: not by the record, not by its sky's row.
    for (const CelestialKind kind : {CelestialKind::Sun, CelestialKind::Moon, CelestialKind::AuthoredSkySun}) {
        Celestial two = c;
        two.body[1].kind = kind;
        expect(!StageLight::resolve(two, orbit->sky, why) && why == "more than one sun", "planted: a second sun is refused");
    }
    StageSky other = orbit->sky;
    other.sun = 1;
    expect(!StageLight::resolve(c, other, why), "planted: a sky that names another sun is refused");

    // Its phases: the light changes, the sun stays.
    CelestialState state;
    state.load(c);
    expect(near(state.illuminance(0), {314.0f, 300.0f, 280.0f}, 0.0f) && state.exposure_low() == 60.0f && state.exposure_high() == 120.0f && state.settled(), "its own light as it loads");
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
    expect(near(state.record().body[0].toward, c.body[0].toward, 0.0f), "no phase moves the sun");
    expect(celestial_set_phase(state, 0, 0.0f) && near(state.illuminance(0), {314.0f, 300.0f, 280.0f}, 0.0f) && state.illuminance(5).x == 0.0f, "back at once");
}

// The faults of pbr_pack.rs `a_damaged_section_is_refused`, and the same answer to each.
void a_damaged_section(const Bytes& whole) {
    std::string why;
    for (std::size_t n = 0; n < whole.size; n += n < 400 ? 1 : 977) {
        why.clear();
        expect(!PbrPak::open(whole.first(n), why) && !why.empty(), "refused: cut at " + std::to_string(n));
    }
    expect(!PbrPak::open(whole.first(whole.size - 16), why) && !PbrPak::open(whole.first(whole.size - 1), why), "refused: cut at its end");
    expect(!PbrPak::open({}, why), "refused: nothing at all");
    for (std::size_t n = 0; n < whole.size; n += 1009) {
        Bytes bad = whole;
        bad.data()[n] ^= std::byte{0x10};
        expect(!PbrPak::open(bad.span(), why), "refused: a bit of byte " + std::to_string(n));
    }
    {
        std::vector<std::uint32_t> moved(whole.size / 4 + 4);
        std::memcpy(moved.data() + 1, whole.span().data(), whole.size);
        const Bytes b(moved);
        expect(!PbrPak::open(b.span().subspan(4, whole.size), why) && why.find("sixteen") != std::string::npos, "refused: a section that starts between rows");
    }
    int planted = 0;
    const auto refused = [&](const char* says, auto&& plant) {
        Bytes bad = whole;
        plant(bad);
        right_its_sum(bad);
        std::string said;
        const bool passed = PbrPak::open(bad.span(), said).has_value();
        expect(!passed && said.find(says) != std::string::npos, std::string("planted: refused with \"") + says + "\", it said \"" + said + "\"");
        ++planted;
    };
    const auto at = [](std::size_t place, auto v) { return [=](Bytes& b) { put_word(b, place, v); }; };
    const auto section = [](std::size_t k) { return 64 + k * 32; };
    const auto row = [&](std::size_t k) {
        std::uint64_t v = 0;
        std::memcpy(&v, whole.span().data() + section(k) + 16, 8);
        return static_cast<std::size_t>(v);
    };
    refused("not a section", at(0, 0u));
    refused("version 2", at(4, 2u));
    refused("another shape", at(8, 64u));
    refused("another shape", at(12, 10u));
    refused("bytes long", at(16, 64u));
    refused("spare word", at(40, 1u));
    refused("another kind", at(section(1), 7u));
    refused("cannot have", at(section(1) + 8, 4u));
    refused("cannot have", [&](Bytes& b) { put_word(b, section(1) + 8, 0xFFFFFFFFu), put_word(b, section(1) + 12, 0xFFFFFFFFu); });
    refused("outside its place", at(section(2) + 16, 0u));
    refused("no records of its own", at(row(0) + 8, 1u));
    refused("out of their order", at(row(0) + 4, 0xFFFFFFFFu));
    refused("a map the table does not hold", at(row(1) + 44, 3u));
    refused("not there", at(row(2) + 12, 3u));
    refused("the uses are out", at(row(2), 6u));
    refused("the maps are out", at(row(3), 9u));
    const std::size_t celestial = row(4) + 32;
    refused("no direction", at(celestial, 3.0f));
    refused("no direction", at(celestial, 0x7FC00000u));
    refused("no direction", at(celestial + 12, 0.0f));
    refused("unknown kind", at(celestial + 28, 9u));
    refused("more than one sun", at(celestial + 48 + 28, static_cast<std::uint32_t>(CelestialKind::AuthoredSkySun)));
    refused("more bodies", at(celestial + offsetof(Celestial, body_count), 5u));
    refused("a stage with none", at(celestial + offsetof(Celestial, body_count), 0u));
    refused("a sky the pak does not hold", at(celestial + offsetof(Celestial, sky_radiance), 1u));
    refused("no exposure", at(celestial + offsetof(Celestial, exposure_low), 500.0f));
    refused("not the one it names", at(celestial + sizeof(Celestial) + 44, 1u));
    refused("no light", at(celestial + sizeof(Celestial), -1.0f));
    refused("no bounds", at(celestial + sizeof(Celestial) + 48, 0u));
    refused("no name", at(row(4), 0u));
    const std::size_t sky = row(5) + 32;
    refused("no size", at(sky, 9u));
    refused("levels are not its own", at(sky, 16u));
    refused("unknown form", at(sky + 4, 2u));
    refused("as long as its levels", at(sky + 48, 5u));
    refused("stars", at(sky + 28, 9u));
    refused("out of its place", at(row(6) + 8, 4u));
    refused("cell of stars", at(row(7) + 4, 5u));
    refused("no direction", at(row(8), 5.0f));
    std::printf("the cooked section: %d planted faults refused, each by its own words\n", planted);
}

}  // namespace

void the_cooked_section(const std::string& folder) {
    const Golden golden = golden_of(folder);
    const Bytes section(golden.section), stream(golden.sky);
    std::string why;
    const std::optional<PbrPak> pak = PbrPak::open(section.span(), why);
    expect(pak.has_value(), "the importer's section is read: " + why);
    the_skys_arithmetic();
    if (!pak) {
        return;
    }
    const auto* records = reinterpret_cast<const std::byte*>(pak->records().data());
    expect(records > section.span().data() && records + pak->records().size_bytes() <= section.span().data() + section.size, "the records are read where they lie");
    for (const SurfaceRecord& r : pak->records()) {
        expect(pack_surface(unpack_surface(r)) == r, "a record packed again is the importer's");
    }
    std::uint64_t sum = 0;
    std::memcpy(&sum, section.span().data() + 24, 8);
    expect(sum == pak_sum(section.span().subspan(64)) && pak->skies()[0].sum == pak_sum(stream.span()), "the sums are the importer's");
    what_it_holds(*pak);
    the_sky(*pak, stream);
    one_sun(*pak);
    a_damaged_section(section);
}

}  // namespace pbr_tests
