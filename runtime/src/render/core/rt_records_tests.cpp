// SPDX-License-Identifier: GPL-3.0-only
// The pak's surfaces as the tracer takes them (core/rt_records.h), on the importer's own golden section: a material finds
// its record and its maps, one whose colour's map is another has none, a damaged section gives nothing, a stage has the
// one sun its record has, a colour the game changes changes the record and no other number of it, and a frame writes
// each record once, on 64 bytes.
#include "render/core/rt_records.h"

#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>

#include "render/core/rt_stages.h"

namespace {

using namespace galaxy::render::core;
namespace pbr = galaxy::pbr;

int g_failed = 0;

void expect(bool good, const std::string& what) {
    if (!good) {
        ++g_failed;
        std::cerr << "FAILED: " << what << '\n';
    }
}

// The golden file's section (pbr_pak_tests.cpp golden_of): pairs of words, `*n` after one is n of it, until `sky`.
std::string section_of(const std::string& path) {
    std::ifstream in(path);
    std::string line, pair, bytes;
    while (std::getline(in, line) && !line.starts_with("sky")) {
        if (line.starts_with("#")) {
            continue;
        }
        std::istringstream pairs(line);
        while (pairs >> pair) {
            const std::uint32_t words[2] = {static_cast<std::uint32_t>(std::stoul(pair.substr(0, 8), nullptr, 16)),
                                            static_cast<std::uint32_t>(std::stoul(pair.substr(8, 8), nullptr, 16))};
            const std::size_t star = pair.find('*');
            for (int n = star == std::string::npos ? 1 : std::stoi(pair.substr(star + 1)); n > 0; --n) {
                bytes.append(reinterpret_cast<const char*>(words), sizeof(words));
            }
        }
    }
    return bytes;
}

void the_pak(const std::string& bytes) {
    RtSurfaces held;
    std::string why;
    expect(held.open(bytes, why), "the golden section opens: " + why);
    if (held.record_count() == 0u) {
        return;
    }
    std::vector<std::byte> copy(bytes.size() + 16u);
    std::byte* const at = copy.data() + (16u - reinterpret_cast<std::uintptr_t>(copy.data()) % 16u) % 16u;
    std::copy_n(reinterpret_cast<const std::byte*>(bytes.data()), bytes.size(), at);
    const std::optional<pbr::PbrPak> pak = pbr::PbrPak::open({at, bytes.size()}, why);
    expect(pak.has_value(), "and for the test: " + why);
    std::size_t with_map = 0u;
    for (const pbr::PakUse& use : pak->uses()) {
        std::array<std::uint64_t, 8> images{};
        for (std::size_t m = 0; m < pak->maps().size() && m < 7u; ++m) {
            images[m + 1u] = pak->maps()[m].image;
        }
        const RtRecordUse found = held.use_of(use.model, use.material, images);
        expect(found.record == use.record, "a material's record");
        const std::uint32_t map = pak->records()[use.record].words[11] & pbr::kNoTexture;
        expect(found.maps[0] == (map == pbr::kNoTexture ? RtRecordUse::kNoMap : map + 1u), "and its colour's map among the draw's");
        if (map != pbr::kNoTexture) {
            ++with_map;
            expect(held.use_of(use.model, use.material, std::array<std::uint64_t, 8>{}).record == RtRecordUse::kNoRecord,
                   "planted: its map gone, it has no record");
        }
        expect(held.use_of(use.model ^ 1u, use.material, images).record == RtRecordUse::kNoRecord, "planted: another model's key finds nothing");
    }
    expect(with_map != 0u, "the golden section has a surface with a map");
    for (const pbr::PakStage& stage : pak->stages()) {
        const std::optional<pbr::StageLight::Sun> key = held.key(rt_stage_hash(stage.name));
        const std::uint32_t body = pbr::key_of(stage.celestial);
        expect(key.has_value() && key->body == body, "a stage's one key light");
        expect(stage.celestial.interior() || body != pbr::kNoSun, "every stage but a room has one");
        if (key && body != pbr::kNoSun) {
            const pbr::CelestialBody& b = stage.celestial.body[body];
            expect(key->toward.x == b.toward.x && key->toward.y == b.toward.y && key->toward.z == b.toward.z, "the way its record has it");
            expect(key->angular_radius == b.angular_radius && key->kind == b.kind, "and its size and kind");
        }
    }
    expect(!held.key(rt_stage_hash("NoSuchStage")).has_value() && !held.key(0u).has_value(), "no stage, no key");
    std::string damaged = bytes;
    damaged[damaged.size() / 2u] = static_cast<char>(damaged[damaged.size() / 2u] ^ 1);
    expect(!held.open(damaged, why) && held.record_count() == 0u && !why.empty(), "planted: one bit wrong, nothing is held");
    expect(!held.open({}, why) && !held.key(rt_stage_hash(pak->stages()[0].name)).has_value(), "a pak with none");
}

void the_live_colour() {
    pbr::SurfaceNumbers s;
    s.gain = {0.5f, 0.25f, 1.0f};
    s.base = {0.25f, 0.0f, 0.0f};
    s.roughness = 0.3f;
    s.vertex_on_map = true;
    s.emission = {100.0f, 100.0f, 100.0f};
    s.texture[0] = 5u;
    const pbr::SurfaceRecord cooked = pbr::pack_surface(s);
    const float was[3] = {0.5f, 0.5f, 0.0f}, half[3] = {0.25f, 1.0f, 0.5f};
    expect(rt_record_live(cooked, was, was) == cooked, "the file's own colours: the record as it is");
    const float unknown[3] = {NAN, 0.5f, 0.5f};
    expect(rt_record_live(cooked, was, unknown) == cooked, "a colour that is no number changes nothing");
    const pbr::SurfaceRecord turned = rt_record_live(cooked, was, half);
    const pbr::SurfaceNumbers n = pbr::unpack_surface(turned);
    const auto near = [](float a, float b) { return std::fabs(a - b) < 0.004f; };
    expect(near(n.gain.x, 0.25f) && near(n.gain.y, 0.5f) && near(n.gain.z, 1.0f), "a channel times what it became");
    expect(near(n.base.x, 0.125f) && near(n.base.y, 0.0f) && near(n.base.z, 0.5f), "a dark one by what was added");
    bool rest = turned.words[10] == cooked.words[10];
    for (int k = 2; k < 16; ++k) {
        rest = rest && (k == 11 || turned.words[k] == cooked.words[k]);
    }
    expect(rest && (turned.words[11] & ~(3u << 28)) == (cooked.words[11] & ~(3u << 28)), "and no other number of it");
    s.pulse = true;
    const float dim[3] = {0.25f, 0.25f, 0.0f};
    const pbr::SurfaceNumbers pulsed = pbr::unpack_surface(rt_record_live(pbr::pack_surface(s), was, dim));
    expect(std::fabs(pulsed.emission.x - 50.0f) < 0.5f, "a light that follows the colour is dimmed with it");
}

// One surface, one roughness and metal, whichever word a pass reads.
void the_look_of_a_record() {
    pbr::SurfaceNumbers s;
    s.roughness = 0.32f;
    s.metalness = 0.0f;
    const pbr::SurfaceRecord ring = pbr::pack_surface(s);
    const std::uint32_t mirror = kRtmtMetal | 0x15u << 8u | 38u << 16u | 255u << 24u;
    const std::uint32_t look = rt_look_of_record(mirror, ring);
    expect((look & 0xFFFFu) == (mirror & 0xFFFFu), "its class and flags stay the look's");
    expect((look >> 16u & 255u) == (ring.words[3] & 255u) && look >> 24u == (ring.words[3] >> 8u & 255u), "its roughness and metal are the record's");
    expect((look >> 16u & 255u) == 82u && look >> 24u == 0u, "0.32, no metal");
    for (const std::uint32_t clear : {kRtmtGlass, kRtmtTranslucent, kRtmtWater, kRtmtWaterFoam}) {
        const std::uint32_t pane = clear | 8u << 16u | 178u << 24u;
        expect(rt_look_of_record(pane, ring) == pane, "a clear class keeps its silvering and its kind of water");
    }
}

void the_list() {
    pbr::SurfaceNumbers s;
    const pbr::SurfaceRecord one = pbr::pack_surface(s);
    s.roughness = 0.1f;
    const pbr::SurfaceRecord two = pbr::pack_surface(s);
    RtRecordList list;
    expect(list.add(one) == 0u && list.add(two) == 1u && list.add(one) == 0u && list.add(two) == 1u && list.size() == 2u, "each once");
    std::vector<std::uint32_t> items(28u * 3u, 7u);
    const std::uint32_t first = list.append_to(items);
    expect(first == 6u && items.size() == (6u + 2u) * 16u, "on 64 bytes after the items");
    expect(std::equal(std::begin(two.words), std::end(two.words), items.begin() + (first + 1u) * 16u), "a number is its place over 64");
    list.clear();
    expect(list.size() == 0u && list.add(two) == 0u, "a new frame begins again");
}

}  // namespace

int main(int count, char** arguments) {
    if (count < 2) {
        std::cerr << "usage: galaxy_rt_records_tests <runtime/src/render/pbr/pbr_pak_golden.txt>\n";
        return 2;
    }
    the_pak(section_of(arguments[1]));
    the_live_colour();
    the_look_of_a_record();
    the_list();
    if (g_failed == 0) {
        std::cout << "PASS\n";
    }
    return g_failed == 0 ? 0 : 1;
}
