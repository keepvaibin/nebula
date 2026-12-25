// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The pak's surfaces as the tracer takes them (core/rt_records.h), on the importer's own golden section: a material finds
// its record and its maps, one whose colour's map is another has none, a damaged section gives nothing, a stage has the
// one sun its record has, a colour the game changes changes the record and no other number of it, a blend of two colours
// is fitted anew (the Toads' caps), the Observatory's pipes of an older pak are neon (rt_mends.h), and a frame writes each
// record once, on 64 bytes.
#include "render/core/rt_records.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "render/core/rt_mends.h"
#include "render/core/rt_program_tint.h"
#include "render/core/rt_stages.h"

namespace shader_text {
using std::max;
using std::min;
inline float saturate(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }
#include "../../../shaders/rt/rt_sky_glow.hlsli"
}  // namespace shader_text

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
        const std::optional<RtStageRecord> record = held.stage(rt_stage_hash(stage.name));
        const std::uint32_t body = pbr::key_of(stage.celestial);
        expect(record.has_value() && record->key.body == body, "a stage's one key light");
        expect(stage.celestial.interior() || body != pbr::kNoSun, "every stage but a room has one");
        if (record && body != pbr::kNoSun) {
            const pbr::StageLight::Sun* key = &record->key;
            const pbr::CelestialBody& b = stage.celestial.body[body];
            expect(key->toward.x == b.toward.x && key->toward.y == b.toward.y && key->toward.z == b.toward.z, "the way its record has it");
            expect(key->angular_radius == b.angular_radius && key->kind == b.kind, "and its size and kind");
        }
    }
    expect(!held.stage(rt_stage_hash("NoSuchStage")).has_value() && !held.stage(0u).has_value(), "no stage, no key");
    std::string damaged = bytes;
    damaged[damaged.size() / 2u] = static_cast<char>(damaged[damaged.size() / 2u] ^ 1);
    expect(!held.open(damaged, why) && held.record_count() == 0u && !why.empty(), "planted: one bit wrong, nothing is held");
    expect(!held.open({}, why) && !held.stage(rt_stage_hash(pak->stages()[0].name)).has_value(), "a pak with none");
}

// A stage's light: the sun white where the open sky's even share meets it, the lighting sky the drawn sky as it is, with a
// soft glow of its hue up to the stage's least where the drawn sky is too dim to light by.
void the_stage_light() {
    const auto luma = [](const float (&c)[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; };
    const auto near = [](float a, float b) { return std::fabs(a - b) < 0.002f; };
    const RtStage plain;
    const auto record_of = [](pbr::CelestialKind kind, pbr::float3 lux, pbr::float3 sky, float low, float high, float lighting = 0.0f) {
        RtStageRecord r;
        r.key.body = 0u;
        r.key.kind = kind;
        r.key.illuminance = lux;
        r.sky = sky;
        r.white_low = low;
        r.white_high = high;
        r.lighting = lighting;
        return r;
    };
    using Kind = pbr::CelestialKind;
    const RtStageRecord beach = record_of(Kind::AuthoredSkySun, {314.0f, 300.0f, 275.0f}, {0.397f, 0.532f, 0.796f}, 80.0f, 160.0f);
    const RtStageLight day = rt_stage_light(&beach, plain, nullptr);
    expect(near(luma(day.sun), 1.0f - kRtSkyShare), "a white face in the day's sun shows white with the sky's even share");
    expect(day.white >= 80.0f && day.white <= 160.0f, "the day's white lies between its record's limits");
    expect(near(day.sun[0] / day.sun[2], 314.0f / 275.0f), "the sun has its record's colour");
    const float painted_sky[3] = {0.397f, 0.532f, 0.796f};
    expect(near(luma(day.sky), luma(painted_sky) * (1.0f - day.taken)) && luma(day.glow) == 0.0f && day.drawn == 1.0f && day.sky[2] >= day.sky[0],
           "a day's sky is mirrored as bright as it is drawn, with no glow (not measured: the record's mean of it)");
    const float seen[3] = {0.25f, 0.3f, 0.45f};
    const RtStageLight measured = rt_stage_light(&beach, plain, seen);
    expect(near(luma(measured.sky), luma(seen) * (1.0f - measured.taken)) && std::equal(day.sun, day.sun + 3, measured.sun),
           "the dome as measured is the sky's light; the sun is the record's alone");
    // A night: the drawn sky too dim, a glow of its hue up to the least the row gives (celestial.tsv lighting), in cd/m2.
    const RtStageRecord moon = record_of(Kind::Moon, {110.0f, 125.0f, 150.0f}, {0.023f, 0.081f, 0.157f}, 25.0f, 90.0f, 12.0f);
    const float black[3] = {0.0002f, 0.0013f, 0.0021f};
    const RtStageLight night = rt_stage_light(&moon, plain, black);
    expect(near(luma(night.sky), 12.0f / night.white) && night.sun[2] > night.sun[0], "a night's sky is raised to its row's least; its moon blue");
    expect(night.sky[2] / night.sky[0] < 1.1f && near(luma(night.glow), luma(night.sky) - luma(black)), "a starfield colours no shade");
    RtStageRecord space = moon;
    space.lighting = 0.0f;
    expect(near(luma(rt_stage_light(&space, plain, black).sky), kRtOpenShare), "a black sky in the open is raised to the one least share");
    // The far side of a planet, which the game lights as it does the near one: no darker than that, and never as bright as a day. A
    // place the game keeps dim keeps the least; a sky that lights by itself, and a room, take nothing of it.
    const float lit[3] = {0.27f, 0.30f, 0.36f}, dim_place[3] = {0.05f, 0.05f, 0.06f}, glaring[3] = {0.9f, 0.9f, 0.9f}, bright_sky[3] = {0.3f, 0.35f, 0.5f};
    const auto sky_at = [&](const float* dome, const float* place) { return luma(rt_stage_light(&space, plain, dome, place).sky); };
    expect(near(sky_at(black, lit), luma(lit)) && sky_at(black, lit) > 1.3f * kRtOpenShare, "a place the game lights is lit under a black sky");
    expect(near(sky_at(black, dim_place), kRtOpenShare) && std::fabs(sky_at(black, glaring) - kRtPlaceMost) < 0.003f, "between the least and the most");
    expect(sky_at(bright_sky, glaring) == sky_at(bright_sky, nullptr), "a sky that lights by itself stays as drawn");
    // A dark stage's own cell is its word: under a black sky no share for every stage, no light of the game's place and no low sun
    // lifts its shade (the Observatory's was 0.42 of white). The sun, and a stage with no cell, stay as they are.
    RtStageRecord dark = record_of(Kind::Sun, {314.0f, 305.0f, 290.0f}, {0.02f, 0.03f, 0.05f}, 50.0f, 120.0f, 13.0f), as_was = dark;
    dark.key.toward = {0.0f, 0.4898f, -0.8718f};
    as_was.key.toward = dark.key.toward;
    as_was.lighting = 0.0f;
    const RtStageLight deep = rt_stage_light(&dark, plain, black, lit), flat = rt_stage_light(&as_was, plain, black, lit);
    expect(near(luma(deep.sky), 13.0f / deep.white) && luma(deep.sky) < 0.6f * kRtOpenShare, "a dark stage's shade is what its row says");
    expect(luma(flat.sky) >= luma(lit) - 0.003f && std::equal(deep.sun, deep.sun + 3, flat.sun), "with no cell it is lit as the game lights the place, and its sun is the same");
    expect(luma(rt_stage_light(&dark, plain, bright_sky, lit).sky) >= luma(deep.sky), "a sky that gives more than its cell is not dimmed to it");
    RtStageRecord indoors = space;
    indoors.room = true;
    indoors.lighting = 10.0f;
    const auto room_at = [&](const float* place) { return luma(rt_stage_light(&indoors, plain, black, place).sky); };
    expect(near(room_at(nullptr), 10.0f / rt_stage_light(&indoors, plain, black).white) && near(room_at(lit), luma(lit)) && room_at(dim_place) == room_at(nullptr) &&
               near(room_at(glaring), kRtPlaceMost),
           "a room's shade is no darker than the game keeps it, never as bright as its light from above");
    // What a closed place's air carries: what the game lays there, to the last bit, wherever the row's gains are 1 (every stage's but two), in the
    // open whatever they are, and with no record. A room whose lamps and fire are traced (the library) keeps the share its row says, in its hue.
    RtStage hearth = plain;
    hearth.sky_gain = 0.1f;
    const auto air_at = [&](const RtStageRecord* stage, const RtStage& row, const float* place) { return rt_stage_light(stage, row, black, place); };
    for (const RtStageRecord* stage : std::initializer_list<const RtStageRecord*>{&space, &dark, &beach, &indoors, nullptr}) {
        for (const RtStage* row : std::initializer_list<const RtStage*>{&plain, &hearth}) {
            if (stage == &indoors && row == &hearth) {
                continue;
            }
            const RtStageLight all = air_at(stage, *row, glaring), some = air_at(stage, *row, lit), none = air_at(stage, *row, nullptr);
            expect(std::equal(all.air, all.air + 3, glaring) && std::equal(some.air, some.air + 3, lit) && luma(none.air) == 0.0f, "a closed place's air is the game's light there");
        }
    }
    const RtStageLight whole = air_at(&indoors, plain, lit), by_fire = air_at(&indoors, hearth, lit);
    bool share = true;
    for (int c = 0; c < 3; ++c) {
        share = share && near(by_fire.air[c], 0.1f * lit[c]) && near(by_fire.sky[c], 0.1f * whole.sky[c]);
    }
    expect(share, "a room's even light goes by its row's gain, all of it alike");
    expect(std::equal(by_fire.sun, by_fire.sun + 3, whole.sun) && by_fire.white == whole.white, "its light from above and its white stay");
    // Under a low sun the sky gives level ground its share of white; under a high one it stays as it is.
    RtStageRecord low = beach;
    const float faint[3] = {0.07f, 0.18f, 0.40f};
    low.key.toward = {0.0f, 0.208f, 0.978f};
    const RtStageLight evening = rt_stage_light(&low, plain, faint);
    expect(near(luma(evening.sky) + 0.208f * luma(evening.sun), kRtLevelShare), "a low sun's level ground has its share of white");
    low.key.toward = {0.0f, 0.643f, 0.766f};
    expect(near(luma(rt_stage_light(&low, plain, faint).sky), kRtOpenShare), "a high sun's sky keeps its share");
    const RtStageLight dim = rt_stage_light(&moon, [] { RtStage r; r.sun_gain = 0.5f; return r; }(), black);
    expect(near(luma(dim.sun), 0.5f * luma(night.sun)) && near(luma(dim.sky), luma(night.sky)), "a row's sun gain is the sun's alone");
    const RtStageLight less = rt_stage_light(&moon, [] { RtStage r; r.sky_gain = 0.55f; return r; }(), black);
    expect(near(less.drawn, 0.55f) && near(luma(less.sky), 0.55f * luma(night.sky)), "a row's sky gain is the whole lighting sky's");
    const RtStageRecord lava = record_of(Kind::LavaSun, {262.0f, 82.6f, 162.0f}, {0.023f, 0.004f, 0.003f}, 70.0f, 160.0f);
    const RtStageLight hot = rt_stage_light(&lava, plain, nullptr);
    expect(luma(hot.sun) < 0.8f && luma(hot.sun) > 0.4f && hot.sun[0] > hot.sun[1], "darker than the eye settles to: darker than white");
    RtStageRecord room = beach;
    room.key.body = pbr::kNoSun;
    room.sky = {0.0f, 0.0f, 0.0f};
    const RtStageLight closed = rt_stage_light(&room, plain, nullptr);
    expect(luma(closed.sun) == 0.0f && near(luma(closed.sky), kRtRoomShare), "a room has no sun, its own light the middle of the display's scale");
    // Row 352 (1637e13a28): one even share was every room's light whatever its record said. The share is only for a record
    // that says nothing; one that says how much lights its room is taken at its word.
    RtStageRecord lit_room = room;
    lit_room.lighting = 40.0f;
    const RtStageLight own = rt_stage_light(&lit_room, plain, nullptr);
    expect(near(luma(own.sky), 40.0f / own.white), "a room's light is what its record gives, not one share for every room");
    expect(closed.white == 80.0f && rt_stage_light(nullptr, plain, nullptr).white == kRtWhiteDefault,
           "a room's white is the least its eye settles to; a stage with no record has the sky picture's unit");
    const RtStageLight mod = rt_stage_light(nullptr, plain, nullptr);
    expect(near(mod.sun[0], 1.0f - kRtSkyShare) && near(mod.sun[2], mod.sun[0]) && near(mod.sky[0], kRtSkyShare), "a mod's stage: an even white sun");
    RtStage lifted;
    lifted.ambient_gain = 2.0f;
    expect(near(luma(rt_stage_light(nullptr, lifted, nullptr).sky), 0.5755f), "an ambient gain is on the display's encoding");
}

// By day the shade has the light of the sky it is seen under, never more than the sun lays on level ground: a white floor
// warm or neutral in the sun and never green or warm in the shade, under any colour of painted sky. Space, a moon and
// lava keep their sky.
void the_day_sun() {
    const auto luma = [](const float (&c)[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; };
    const RtStage plain;
    RtStageRecord noon;
    noon.key.body = 0u;
    noon.key.kind = pbr::CelestialKind::AuthoredSkySun;
    noon.key.illuminance = {330.0f, 305.0f, 260.0f};
    noon.white_low = 80.0f;
    noon.white_high = 160.0f;
    const float skies[5][3] = {{0.09f, 0.61f, 0.93f}, {0.01f, 0.2f, 0.75f}, {0.8f, 0.3f, 0.4f}, {0.9f, 0.5f, 0.1f}, {0.1f, 0.5f, 0.1f}};
    for (const auto& dome : skies) {
        const RtStageLight light = rt_stage_light(&noon, plain, dome);
        float floor[3];
        for (int c = 0; c < 3; ++c) {
            floor[c] = kRtFullSun * light.sun[c] + light.sky[c];
        }
        const float ratio = kRtFullSun * luma(light.sun) / luma(light.sky);
        const float shown = std::max(luma(dome), kRtOpenShare);
        expect(ratio > kRtSunToSky - 0.01f && std::fabs(luma(light.sky) - std::min(shown, kRtFullSun * luma(light.sun) / kRtSunToSky)) < 0.01f,
               "by day the shade has the drawn sky's light, never more than the sun lays, never under the open floor");
        expect(luma(light.sky) < 0.75f * luma(floor), "a day's shadow is at least a quarter darker than the ground about it");
        expect(light.day == (luma(dome) > kRtOpenShare) && rt_day_word(light) == (light.day ? 1.0f + light.taken : 0.0f),
               "the shaders are told of a day whether or not the sun keeps a share of its sky");
        expect(light.sky[2] >= light.sky[1] && light.sky[2] >= light.sky[0], "a day's shade is bluish or neutral, never green");
        expect(floor[0] >= floor[1] * 0.99f && floor[0] >= floor[2] && floor[0] <= floor[2] * (kRtWhiteTint + 0.005f),
               "a white floor in the day's sun is warm or neutral");
        expect(light.drawn == 1.0f, "mirrors keep the sky as it is drawn");
    }
    const float black[3] = {0.0002f, 0.0013f, 0.0021f}, bright[3] = {0.09f, 0.61f, 0.93f};
    // A glaring sun leaves the sky as it is drawn; a sky drawn brighter than the sun's light on the ground gives no more
    // than that.
    RtStageRecord glare = noon;
    glare.key.illuminance = {860.0f, 800.0f, 690.0f};
    const RtStageLight hard = rt_stage_light(&glare, plain, bright);
    expect(hard.day && hard.taken == 0.0f && std::fabs(luma(hard.sky) - luma(bright)) < 0.01f, "a glaring day's shade has its sky's whole light");
    const float white_sky[3] = {0.95f, 0.95f, 1.0f};
    const RtStageLight pale = rt_stage_light(&noon, plain, white_sky);
    expect(pale.taken > 0.2f && std::fabs(kRtFullSun * luma(pale.sun) / luma(pale.sky) - kRtSunToSky) < 0.05f,
           "a sky drawn brighter than the sun's light on the ground gives as much and no more");
    RtStageRecord snow = noon;
    snow.key.illuminance = {285.0f, 295.0f, 310.0f};
    const RtStageLight cold = rt_stage_light(&snow, plain, bright);
    expect(std::fabs(cold.sun[2] - cold.sun[0]) < 0.002f, "a day's bluish sun comes to neutral");
    RtStageRecord space = noon;
    space.key.kind = pbr::CelestialKind::Sun;
    expect(rt_stage_light(&space, plain, black).taken == 0.0f && std::fabs(luma(rt_stage_light(&space, plain, black).sky) - kRtOpenShare) < 0.002f,
           "under the black of space the shade keeps its least");
    for (const pbr::CelestialKind kind : {pbr::CelestialKind::Moon, pbr::CelestialKind::LavaSun, pbr::CelestialKind::PlanetShine}) {
        RtStageRecord other = noon;
        other.key.kind = kind;
        expect(rt_day_word(rt_stage_light(&other, plain, bright)) == 0.0f, "a moon's, a lava sun's and a planet's stage keep their sky");
    }
}

// The open stages' light, from the sun's and the sky picture's colours a run logged (a file: name, sun|moon|other, the
// sun's r g b, the dome's r g b): sun to sky on level ground, a white floor's colour in the sun and in the shade.
void print_day_table(const std::string& path) {
    std::ifstream in(path);
    std::printf("stage\tkey\tsun:sky\tfloor in the sun r g b\tshade r g b\tsky kept from bodies\n");
    for (std::string name, key; in >> name >> key;) {
        float sun[3], dome[3];
        for (float& c : sun) {
            in >> c;
        }
        for (float& c : dome) {
            in >> c;
        }
        RtStageRecord record;
        record.key.body = 0u;
        record.key.kind = key == "sun" ? pbr::CelestialKind::AuthoredSkySun : key == "moon" ? pbr::CelestialKind::Moon : pbr::CelestialKind::LavaSun;
        record.key.illuminance = {sun[0] * 314.159265f, sun[1] * 314.159265f, sun[2] * 314.159265f};
        record.white_low = record.white_high = 100.0f;
        const RtStageLight light = rt_stage_light(&record, RtStage{}, dome);
        const auto luma = [](const float (&c)[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; };
        float floor[3];
        for (int c = 0; c < 3; ++c) {
            floor[c] = kRtFullSun * light.sun[c] + light.sky[c];
        }
        std::printf("%s\t%s\t%.1f\t%.3f %.3f %.3f\t%.3f %.3f %.3f\t%.2f\n", name.c_str(), key.c_str(), kRtFullSun * luma(light.sun) / luma(light.sky),
                    floor[0], floor[1], floor[2], light.sky[0], light.sky[1], light.sky[2], light.taken);
    }
}

// The lighting sky's glow (rt_sky_glow.hlsli, the shaders' own text): its mean over every direction is 1 to 1.1, so the sky's
// mean stays about the stage's number; brighter above and toward the sky's brightest part, never black anywhere.
void the_sky_glow() {
    using shader_text::rt_sky_glow_shape;
    double sum = 0.0;
    float least = 10.0f;
    constexpr int kRings = 400, kTurns = 64;
    for (int i = 0; i < kRings; ++i) {  // rings of equal area about the up axis; the bright part 40 degrees off it
        const float above = -1.0f + (2.0f * static_cast<float>(i) + 1.0f) / static_cast<float>(kRings);
        const float level = std::sqrt(1.0f - above * above);
        for (int k = 0; k < kTurns; ++k) {
            const float turn = 6.2831853f * (static_cast<float>(k) + 0.5f) / static_cast<float>(kTurns);
            const float toward = 0.766f * above + 0.643f * level * std::cos(turn);
            const float shape = rt_sky_glow_shape(above, toward);
            sum += shape;
            least = std::min(least, shape);
        }
    }
    expect(sum / (kRings * kTurns) > 1.0 && sum / (kRings * kTurns) < 1.1, "the glow's mean over the sky is about 1");
    expect(least >= 0.7f, "ground that hangs toward the world's down has light too");
    expect(rt_sky_glow_shape(1.0f, 0.0f) > 2.0f * rt_sky_glow_shape(-1.0f, 0.0f), "brighter above than below");
    expect(rt_sky_glow_shape(0.0f, 1.0f) > rt_sky_glow_shape(0.0f, 0.0f) && rt_sky_glow_shape(0.0f, -1.0f) == rt_sky_glow_shape(0.0f, 0.0f),
           "brighter toward its brightest part");
    // The glow follows the drawn sky (Battlerock's saucers mirrored an even grey): the mean of a sky half dark, half bright stays 1.
    using shader_text::rt_sky_glow_drawn;
    const float dark = rt_sky_glow_drawn(0.01f, 0.04f, 0.3f), bright = rt_sky_glow_drawn(0.07f, 0.04f, 0.3f);
    expect(std::abs(0.5f * (dark + bright) - 1.0f) < 1e-4f && bright > 5.0f * dark, "metal under a night sky mirrors its light and dark");
    expect(rt_sky_glow_drawn(9.0f, 0.04f, 0.3f) == 4.0f, "a star is no lamp in a mirror");
    expect(rt_sky_glow_drawn(0.0f, 0.0f, 0.3f) > 0.99f, "a black sky's glow is even");
    // Read back from the sum, for paint that mirrors the drawn sky alone: under a night sky, a dim one, a day's.
    using shader_text::rt_sky_glow_lit;
    for (const auto& [own, even] : {std::pair{0.04f, 0.3f}, std::pair{0.01f, 0.35f}, std::pair{0.5f, 0.05f}, std::pair{0.0f, 0.3f}}) {
        for (const float shown : {0.0f, 0.3f * own, own, 2.5f * own, 3.9f * own, 4.0f * own, 20.0f * own}) {
            const float glow = 1.4f * even, part = rt_sky_glow_drawn(shown, own, even);
            expect(std::abs(rt_sky_glow_lit(shown + glow * part, glow, own, even) - part) < 1e-3f, "the glow in a sky's light is read back");
        }
    }
}

// White stays white: under every sun colour (every hue, pale to strong, and none) and every sky colour (every hue, pale
// to full, dim to bright), so under every stage's, the sky alone tints a white face by kRtShadeTint at the most, and a
// level face in the sun and the sky by kRtWhiteTint in a white day's sun (kRtShadeTint in a night's or a coloured one),
// red the most under any warm sun. Dusty Dune's measured sky made its sand mint (the colours below).
void white_stays_white() {
    const auto most_over_least = [](const float (&c)[3]) { return std::max({c[0], c[1], c[2]}) / std::min({c[0], c[1], c[2]}); };
    const auto light_of = [](const float (&c)[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; };
    const auto colour = [](int hue, float full, float bright, float (&out)[3]) {
        for (int c = 0; c < 3; ++c) {
            const float turn = std::fmod(hue / 6.0f + 6.0f - 2.0f * c + 3.0f, 6.0f) - 3.0f;
            out[c] = bright * (1.0f - full + full * std::clamp(2.0f - std::fabs(turn), 0.0f, 1.0f)) + 0.001f;
        }
    };
    bool shade_held = true, floor_held = true, lum_kept = true;
    for (int sun_hue = 0; sun_hue < 12; ++sun_hue) {
        for (float sun_full : {0.0f, 0.15f, 0.25f, 0.6f, -1.0f}) {
            float sun[3] = {0.0f, 0.0f, 0.0f};
            if (sun_full >= 0.0f) {
                colour(sun_hue * 3, sun_full, 0.9f, sun);
            }
            for (int hue = 0; hue < 36; hue += 2) {
                for (float full : {0.1f, 0.4f, 1.0f}) {
                    for (float bright : {0.02f, 0.2f, 0.9f}) {
                        float sky[3];
                        colour(hue, full, bright, sky);
                        const RtWhiteHeld held = rt_white_held(sun, sky);
                        const bool lit = sun_full >= 0.0f, warm = lit && sun[0] >= sun[2];
                        const float bound = warm && most_over_least(sun) <= kRtShadeTint ? kRtWhiteTint : kRtShadeTint;
                        float shade[3], floor[3];
                        for (int c = 0; c < 3; ++c) {
                            shade[c] = sky[c] + (light_of(sky) - sky[c]) * held.sky;
                            floor[c] = kRtFullSun * (lit ? sun[c] + (light_of(sun) - sun[c]) * held.sun : 0.0f) + shade[c];
                        }
                        lum_kept = lum_kept && std::fabs(light_of(shade) - light_of(sky)) < 1e-4f;
                        shade_held = shade_held && most_over_least(shade) <= kRtShadeTint + 0.001f;
                        floor_held = floor_held && (!lit || (most_over_least(floor) <= bound + 0.001f &&
                                                             (!warm || std::max(floor[1], floor[2]) <= floor[0] * 1.011f)));
                    }
                }
            }
        }
    }
    expect(lum_kept, "held colour keeps the sky's luminance");
    expect(shade_held, "open shade under any sky keeps white within the shade's bound");
    expect(floor_held, "a level white face in any sun and sky stays near white, red the most under a warm sun");
    const float dune_sun[3] = {0.938f, 0.867f, 0.739f}, dune_sky[3] = {0.091f, 0.609f, 0.938f};
    const RtWhiteHeld dune = rt_white_held(dune_sun, dune_sky);
    expect(dune.sun == 0.0f && dune.sky > 0.7f, "Dusty Dune keeps its warm sun; its sky's light gives up its cyan");
    const float soft[3] = {0.21f, 0.22f, 0.23f};
    const RtWhiteHeld kept = rt_white_held(dune_sun, soft);
    const float white_sun[3] = {0.88f, 0.86f, 0.84f};
    expect(rt_white_held(white_sun, soft).sun == 0.0f && rt_white_held(white_sun, soft).sky == 0.0f && kept.sky == 0.0f,
           "a sun and sky that tint nothing keep all their colour");
    // As the stage takes it.
    RtStageRecord sands{};
    sands.key.body = 0;
    sands.key.kind = pbr::CelestialKind::Sun;
    sands.key.illuminance = {330.0f, 305.0f, 260.0f};
    sands.white_low = 50.0f;
    sands.white_high = 200.0f;
    const RtStageLight light = rt_stage_light(&sands, RtStage{}, dune_sky);
    float floor[3];
    for (int c = 0; c < 3; ++c) {
        floor[c] = kRtFullSun * light.sun[c] + light.sky[c];
    }
    expect(most_over_least(floor) <= kRtWhiteTint + 0.001f && floor[1] <= floor[0] * 1.011f && most_over_least(light.sky) <= kRtShadeTint + 0.001f,
           "a stage's sunlit sand under a cyan painted sky is not mint");
}

// A room has no sun: the brightest of its portals from above is its key, traced as a sun is, so what stands in it casts
// a shadow. Level windows give none, their light the room's even share; a stage with a sun keeps it.
void the_room_key() {
    const auto portal = [](pbr::float3 toward, float radius, float lux) {
        pbr::CelestialPortal p;
        p.toward = toward;
        p.angular_radius = radius;
        p.illuminance = {lux, lux, lux};
        return p;
    };
    const pbr::CelestialPortal ways[3] = {portal({0.0f, 0.0f, 1.0f}, 0.17f, 100.0f), portal({0.0f, 0.97f, 0.2431f}, 0.35f, 14.0f),
                                          portal({0.0f, 0.5f, -0.866f}, 0.2f, 5.0f)};
    RtStageRecord room;
    room.key.body = pbr::kNoSun;
    rt_room_key(room, std::span(ways));
    expect(room.room && room.key.body != pbr::kNoSun && room.key.toward.y == 0.97f && room.key.angular_radius == 0.35f && room.key.illuminance.x == 14.0f,
           "the brightest portal from above is the room's key, at its own width and light");
    RtStageRecord level;
    level.key.body = pbr::kNoSun;
    rt_room_key(level, std::span(ways, 1u));
    expect(level.room && level.key.body == pbr::kNoSun && std::fabs(level.lighting - 100.0f / (4.0f * 3.14159265f)) < 0.001f,
           "a room of level windows has no key, and their light is its even share");
    RtStageRecord lit;
    lit.key.body = 0u;
    lit.key.toward = {0.0f, 1.0f, 0.0f};
    rt_room_key(lit, std::span(ways));
    expect(!lit.room && lit.key.toward.y == 1.0f, "a stage with a sun is no room");
    // Each light once: what a white face turned to the portal takes is the portal's lux and the row's even share, no
    // room's even light besides. Before the key, the room's even light stood for its portals.
    const auto luma = [](const float (&c)[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; };
    const float none[3] = {0.0f, 0.0f, 0.0f};
    RtStageRecord dark;
    dark.key.body = pbr::kNoSun;
    dark.white_low = 20.0f;
    dark.white_high = 70.0f;
    const RtStageLight before = rt_stage_light(&dark, RtStage{}, none);
    expect(std::fabs(luma(before.sun) + luma(before.sky) - kRtRoomShare) < 0.001f, "without a key: the room's even light alone");
    rt_room_key(dark, std::span(ways));
    const float portal_share = 14.0f / (3.14159265f * 20.0f);
    const RtStageLight keyed = rt_stage_light(&dark, RtStage{}, none);
    const float others_share = (100.0f + 5.0f) / (4.0f * 3.14159265f) / 20.0f;
    expect(std::fabs(luma(keyed.sun) - portal_share) < 0.001f && std::fabs(luma(keyed.sky) - others_share) < 0.001f,
           "with it: the portal's lux over white, and the other windows' light spread over the room, no more");
    dark.lighting = 1.6f;
    const RtStageLight even = rt_stage_light(&dark, RtStage{}, none);
    expect(std::fabs(luma(even.sun) + luma(even.sky) - (portal_share + 1.6f / 20.0f)) < 0.001f, "the even share is the row's lighting and nothing more");
    const float green[3] = {0.1f, 0.5f, 0.1f};  // a bright picture outside the room
    const RtStageLight painted = rt_stage_light(&dark, RtStage{}, green);
    expect(painted.drawn == 0.0f && std::fabs(luma(painted.sky) - 1.6f / 20.0f) < 0.001f && luma(painted.sky) < luma(painted.sun),
           "a room is not lit by the picture outside it: the portal stays its main light");
}

// A stage with a sun and a planet below: the planet lights too, from below, by its own lux.
void the_second_body() {
    pbr::CelestialBody bodies[2]{};
    bodies[0].toward = {0.0f, 1.0f, 0.0f};
    bodies[0].illuminance = {314.0f, 314.0f, 314.0f};
    bodies[0].kind = pbr::CelestialKind::AuthoredSkySun;
    bodies[1].toward = {0.0f, -1.0f, 0.0f};
    bodies[1].angular_radius = 1.5533f;  // 89 degrees
    bodies[1].illuminance = {157.0f, 157.0f, 157.0f};
    bodies[1].kind = pbr::CelestialKind::PlanetShine;
    RtStageRecord record;
    record.key.body = 0u;
    record.key.toward = bodies[0].toward;
    record.key.illuminance = bodies[0].illuminance;
    record.white_low = 50.0f;
    record.white_high = 150.0f;
    const float none[3] = {0.0f, 0.0f, 0.0f};
    const RtStageLight alone = rt_stage_light(&record, RtStage{}, none);
    rt_second_body(record, std::span(bodies));
    const RtStageLight with = rt_stage_light(&record, RtStage{}, none);
    expect(alone.body[0] == 0.0f && std::fabs(with.body[0] - 157.0f / (3.14159265f * with.white)) < 1e-4f && with.sun[0] == alone.sun[0],
           "the planet lights by its lux, the sun as it did");
    expect(std::fabs(with.sky[0] - alone.sky[0] - (with.body[0] - alone.sky[0]) * 0.5f * (1.0f - with.body_rim)) < 1e-4f && with.sky[0] > alone.sky[0],
           "and in the sky's mean by its share of every direction");
    using shader_text::rt_sky_body;
    expect(rt_sky_body(0.1f, 1.0f, with.body_rim, 0.4f) == 0.4f && rt_sky_body(0.1f, -1.0f, with.body_rim, 0.4f) == 0.1f &&
               rt_sky_body(0.6f, 1.0f, with.body_rim, 0.4f) == 0.6f,
           "a way into the planet meets its light, one away the sky, a brighter picture of it stays");
    record.key.both_ways = true;
    rt_second_body(record, std::span(bodies));
    expect(record.fill_light.x == 0.0f, "bodies across from each other already light both ways");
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
    // A Star Bit: one colour, its light its art's. The file's is red (190 51 11); the game sets each its own.
    pbr::SurfaceNumbers bit;
    bit.gain = {190.0f / 255.0f, 51.0f / 255.0f, 11.0f / 255.0f};
    bit.emission = {90.0f, 90.0f, 90.0f};
    const float red[3] = {bit.gain.x, bit.gain.y, bit.gain.z}, blue[3] = {20.0f / 255.0f, 90.0f / 255.0f, 230.0f / 255.0f};
    const pbr::SurfaceNumbers turned_blue = pbr::unpack_surface(rt_record_live(pbr::pack_surface(bit), red, blue));
    expect(near(turned_blue.gain.x, blue[0]) && near(turned_blue.gain.y, blue[1]) && std::fabs(turned_blue.gain.z - blue[2]) < 0.02f,
           "a red Star Bit turned blue is the blue the game gave it");
    expect(std::fabs(turned_blue.emission.x - 90.0f) < 0.5f, "its light keeps its strength, its hue the live colour's");
    bool rest = turned.words[10] == cooked.words[10];
    for (int k = 2; k < 16; ++k) {
        rest = rest && (k == 11 || turned.words[k] == cooked.words[k]);
    }
    expect(rest && (turned.words[11] & ~(3u << 28)) == (cooked.words[11] & ~(3u << 28)), "and no other number of it");
    s.pulse = true;
    const float dim[3] = {0.25f, 0.25f, 0.0f};
    const pbr::SurfaceNumbers pulsed = pbr::unpack_surface(rt_record_live(pbr::pack_surface(s), was, dim));
    expect(std::fabs(pulsed.emission.x - 50.0f) < 0.5f, "a light that follows the colour is dimmed with it");
    // A bomb: dark metal of its own colour over a program that shows next to nothing until the game turns its register red.
    pbr::SurfaceNumbers bomb;
    bomb.gain = {0.5f, 0.5f, 0.5f};
    bomb.base = {0.0f, 0.0f, 0.0f};
    bomb.metalness = 1.0f;
    const float off[3] = {-0.35f, -0.35f, -0.35f}, hot[3] = {0.6f, 0.0f, -0.3f}, grey[3] = {0.6f, 0.6f, 0.6f};
    const pbr::SurfaceNumbers burst = pbr::unpack_surface(rt_record_live(pbr::pack_surface(bomb), off, hot));
    expect(near(burst.gain.x, 0.5f) && near(burst.gain.y, 0.0f) && near(burst.gain.z, 0.0f), "a dark metal the game turns red is red");
    const pbr::SurfaceNumbers lit = pbr::unpack_surface(rt_record_live(pbr::pack_surface(bomb), off, grey));
    expect(near(lit.gain.x, 0.5f) && near(lit.gain.y, 0.5f) && near(lit.gain.z, 0.5f), "one it turns grey stays the metal it is");
    bomb.metalness = 0.0f;
    const pbr::SurfaceNumbers paint = pbr::unpack_surface(rt_record_live(pbr::pack_surface(bomb), off, hot));
    expect(near(paint.base.x, 0.6f) && near(paint.base.y, 0.0f) && near(paint.base.z, 0.0f), "a paint gains what is seen, not what lay under black");
    // A steep line keeps its zero: Freezeflame's snow terraces (a gain near the range's end over a base of -6) stay white.
    pbr::SurfaceNumbers snow{};
    snow.gain = {7.311f, 7.577f, 8.0f};
    snow.base = {-6.137f, -6.356f, -6.622f};
    const float mid[3] = {0.5f, 0.5f, 0.5f}, light[3] = {0.7f, 0.7f, 0.7f};
    const pbr::SurfaceNumbers white = pbr::unpack_surface(rt_record_live(pbr::pack_surface(snow), mid, light));
    const float texel = 0.94f;
    expect(white.gain.x * texel + white.base.x >= snow.gain.x * texel + snow.base.x - 0.05f && white.gain.z * texel + white.base.z >= snow.gain.z * texel + snow.base.z - 0.05f,
           "a lighter colour never darkens a steep line: " + std::to_string(white.gain.x * texel + white.base.x) + " and " + std::to_string(white.gain.z * texel + white.base.z));
}

// The Toads' cap (Kinopio.bdl Clothes_v): its first stage, clamp(2 (C0 + map^2)) over map 0, C0 by ColorChange.brk. The
// record is the cook's of the red one, the vertex colour on its gain and its base as the cook has it.
void the_two_colour_blend() {
    const auto halves = [](int low, int high) {
        return static_cast<std::uint32_t>(static_cast<std::uint16_t>(low)) | static_cast<std::uint32_t>(static_cast<std::uint16_t>(high)) << 16u;
    };
    struct Toad {
        const char* name;
        int c0[3];
        float spot_low[3], spot_high[3];  // what its spots show, within
    };
    const Toad toads[5] = {
        {"blue", {-74, -46, 0}, {0.0f, 0.35f, 0.95f}, {0.25f, 0.65f, 1.0f}},
        {"green", {-103, 0, -103}, {0.0f, 0.95f, 0.0f}, {0.05f, 1.0f, 0.05f}},
        {"purple", {68, -98, 0}, {0.95f, 0.0f, 0.65f}, {1.0f, 0.05f, 1.0f}},
        {"red", {211, -103, -107}, {0.95f, 0.0f, 0.0f}, {1.0f, 0.1f, 0.1f}},
        {"yellow", {244, 49, -88}, {0.95f, 0.95f, 0.0f}, {1.0f, 1.0f, 0.1f}},
    };
    const Toad& red = toads[3];
    std::vector<std::uint32_t> program(kRtProgramHeadWords + kRtProgramStageWords, 0u);
    program[0] = 1u;  // one stage, no colour channel
    for (int t = 1; t <= 4; ++t) {
        program[t] = 0x03020100u;  // each swap table as it is
    }
    program[5] = halves(red.c0[0], red.c0[1]);
    program[6] = halves(red.c0[2], 0);
    std::uint32_t* const stage = program.data() + kRtProgramHeadWords;
    stage[1] = 15u | 8u << 8u | 8u << 16u | 2u << 24u;  // zero, the map, the map, C0
    stage[2] = 1u << 12u | 1u << 16u;                   // added, doubled, clamped
    stage[3] = 0x07070707u;                             // no alpha
    stage[4] = 1u << 16u;
    const auto live_of = [&](int r, int g, int b) {
        std::array<std::uint32_t, 15> block{};
        block[0] = 1u;  // C0
        block[1] = halves(r, g);
        block[2] = halves(b, 0);
        return block;
    };

    float mid[4], same[4], cap[4];
    expect(rt_program_evaluate(program.data(), program.size(), 7u, 0.0f, nullptr, mid) &&
               rt_program_evaluate(program.data(), program.size(), 7u, 0.0f, nullptr, same, 0.5f) &&
               rt_program_evaluate(program.data(), program.size(), 7u, 0.0f, nullptr, cap, 0.95f),
           "the cap's stage evaluates");
    expect(std::equal(mid, mid + 4, same), "no texel given is mid grey");
    expect(mid[0] == 1.0f && mid[1] == 0.0f && std::fabs(cap[1] - 2.0f * (-103.0f / 255.0f + 0.9025f)) < 0.001f, "at the texel given");

    pbr::SurfaceNumbers s;
    s.gain = {0.0f, 4.93f, 4.81f};
    s.base = {1.91f, -2.83f, -2.79f};
    s.roughness = 0.4f;
    s.texture[0] = 5u;
    s.texture[3] = 5u;
    s.vertex_on_map = true;
    s.vertex_on_base = true;
    const pbr::SurfaceRecord cooked = pbr::pack_surface(s);
    // The record's colour at a texel as the shader has it (surface_closure.hlsli pbr_art: past white it comes down whole).
    const auto art = [](const pbr::SurfaceRecord& record, float texel) {
        const pbr::SurfaceNumbers n = pbr::unpack_surface(record);
        std::array<float, 3> c = {std::max(n.gain.x * texel + n.base.x, 0.0f), std::max(n.gain.y * texel + n.base.y, 0.0f),
                                  std::max(n.gain.z * texel + n.base.z, 0.0f)};
        const float over = std::max({c[0], c[1], c[2], 1.0f});
        for (float& v : c) {
            v /= over;
        }
        return c;
    };
    const auto lifted = [](const pbr::SurfaceRecord& record, float texel) {
        const pbr::SurfaceNumbers n = pbr::unpack_surface(record);
        return std::min({n.gain.x * texel + n.base.x, n.gain.y * texel + n.base.y, n.gain.z * texel + n.base.z});
    };
    const float captain = lifted(cooked, 0.95f);
    expect(captain > 1.7f, "the captain's cap is lifted past white");

    const auto at_file = live_of(red.c0[0], red.c0[1], red.c0[2]);
    expect(rt_record_program(cooked, program.data(), program.size(), 7u, at_file.data()) == cooked, "the file's own C0: the record as it is");

    for (const Toad& toad : toads) {
        const auto block = live_of(toad.c0[0], toad.c0[1], toad.c0[2]);
        const pbr::SurfaceRecord turned = rt_record_program(cooked, program.data(), program.size(), 7u, block.data());
        const std::string name = toad.name;
        const std::array<float, 3> top = art(turned, 0.95f), spot = art(turned, 0.6f);
        expect(std::min({top[0], top[1], top[2]}) > 0.9f, name + " Toad: a white cap");
        // Past white the shader shows white, so the captain's lift is the floor: a fit dimmer than it greys the cap.
        expect(lifted(turned, 0.95f) > captain - 0.15f, name + " Toad: lifted as the captain's, " + std::to_string(lifted(turned, 0.95f)));
        for (int c = 0; c < 3; ++c) {
            expect(spot[c] >= toad.spot_low[c] && spot[c] <= toad.spot_high[c],
                   name + " Toad: its spots' channel " + std::to_string(c) + " is " + std::to_string(spot[c]));
        }
        bool rest = turned.words[10] == cooked.words[10];
        for (int k = 2; k < 16; ++k) {
            rest = rest && (k == 11 || turned.words[k] == cooked.words[k]);
        }
        expect(rest && (turned.words[11] & ~(3u << 28)) == (cooked.words[11] & ~(3u << 28)), name + " Toad: the gain and base alone");
        if (name == "green") {
            // Its red and blue run the curve the cook fitted for the red one's green (C0 -103): the fit is the cook's.
            const pbr::SurfaceNumbers n = pbr::unpack_surface(turned);
            for (const float texel : {0.6f, 0.95f}) {
                const float cooks = std::max(s.gain.y * texel + s.base.y, 0.0f);
                for (const float fitted : {n.gain.x * texel + n.base.x, n.gain.z * texel + n.base.z}) {
                    expect(std::fabs(std::max(fitted, 0.0f) - cooks) < 0.15f,
                           "the fit of the cap's curve is the cook's, " + std::to_string(fitted) + " at " + std::to_string(texel));
                }
            }
        }
    }

    // A fade is one share of each channel: the cook's gain and base keep their shape through it. A second stage times C1,
    // white in the file and half that now; at a mid grey the red one's green and blue are dark, at white they are not.
    std::vector<std::uint32_t> faded = program;
    faded.resize(program.size() + kRtProgramStageWords, 0u);
    faded[0] = 2u;
    faded[7] = halves(255, 255);
    faded[8] = halves(255, 0);
    std::uint32_t* const times = faded.data() + kRtProgramHeadWords + kRtProgramStageWords;
    times[1] = 15u | 0u << 8u | 4u << 16u | 15u << 24u;  // zero to the last colour, by C1
    times[2] = 1u << 16u;
    times[3] = 0x07070707u;
    times[4] = 1u << 16u;
    auto half = at_file;
    half[0] = 3u;  // C0 as the file has it, and C1
    half[3] = halves(128, 128);
    half[4] = halves(128, 0);
    const pbr::SurfaceNumbers dimmed = pbr::unpack_surface(rt_record_program(cooked, faded.data(), faded.size(), 7u, half.data()));
    const pbr::SurfaceNumbers kept = pbr::unpack_surface(cooked);
    const float share = 128.0f / 255.0f;
    const auto shares = [share](pbr::float3 now, pbr::float3 was) {
        return std::fabs(now.x - share * was.x) < 0.02f && std::fabs(now.y - share * was.y) < 0.02f && std::fabs(now.z - share * was.z) < 0.02f;
    };
    expect(shares(dimmed.gain, kept.gain) && shares(dimmed.base, kept.base),
           "a half fade: every gain and base half the cook's, " + std::to_string(dimmed.gain.y) + " " + std::to_string(dimmed.base.y));

    // What the game's values turn wholly black is black at every look: its shine and its metal go too, all of it at black and
    // none of it from a quarter up (the Observatory's locked floors and its gold trim). A paint black in the file keeps its lacquer.
    {
        pbr::SurfaceNumbers gold = pbr::unpack_surface(cooked);
        gold.metalness = 1.0f;
        gold.f0 = {1.0f, 0.66f, 0.15f};
        std::vector<std::uint32_t> dark = faded;  // C1 none in the file: black there, and black now
        dark[7] = halves(0, 0);
        dark[8] = halves(0, 0);
        const auto shine_of = [&](const pbr::SurfaceRecord& record, const std::vector<std::uint32_t>& words, int level) {
            auto block = half;
            block[3] = halves(level, level);
            block[4] = halves(level, 0);
            return pbr::unpack_surface(rt_record_program(record, words.data(), words.size(), 7u, block.data()));
        };
        const pbr::SurfaceNumbers whole = pbr::unpack_surface(cooked), black = shine_of(cooked, faded, 0), dim = shine_of(cooked, faded, 32);
        const pbr::SurfaceNumbers lit = shine_of(cooked, faded, 128), paint = shine_of(cooked, dark, 0), trim = shine_of(pbr::pack_surface(gold), faded, 0);
        expect(black.ior == 1.0f && black.coat == 0.0f && black.metalness == 0.0f, "held black by the game: nothing mirrors, index " + std::to_string(black.ior));
        expect(dim.ior > 1.1f && dim.ior < whole.ior - 0.1f, "half way to black its shine is half gone, index " + std::to_string(dim.ior));
        expect(lit.ior == whole.ior, "at half its light all its shine is there, index " + std::to_string(lit.ior));
        expect(trim.metalness == 0.0f && trim.ior == 1.0f, "gold the game turns black is no gold, metal " + std::to_string(trim.metalness));
        expect(paint.ior == whole.ior, "a paint black in the file keeps its shine, index " + std::to_string(paint.ior));
        // The Observatory's parts, held off: the game's black is no paint to make slate of (a lawn, a floor: one black, no shadow on it).
        auto none = half;
        none[3] = halves(0, 0);
        none[4] = halves(0, 0);
        const std::uint32_t* const off = rt_record_values(true, none.data());
        const pbr::SurfaceNumbers slate = pbr::unpack_surface(off == nullptr ? cooked : rt_record_program(cooked, faded.data(), faded.size(), 7u, off));
        const auto most = [](const pbr::SurfaceNumbers& s) { return std::max({s.gain.x + s.base.x, s.gain.y + s.base.y, s.gain.z + s.base.z}); };
        expect(most(slate) == most(whole) && most(whole) > 0.1f, "a part held off keeps the file's paint, " + std::to_string(most(slate)));
        expect(most(black) <= 0.0f, "by the game's values it has none, " + std::to_string(most(black)));
        expect(rt_record_values(false, none.data()) == none.data(), "a part that is on follows the game");
    }

    // From one value the game gives to the next nothing steps: C0 walked out from the file's, a channel or all three, up and down, by
    // one part in 255 at a time. At the texels the cap uses, what is shown moves by no more than 8 parts in 255 over the program's
    // own change there (a record's gain and base are held to 4, times 8 over ten bits). The planted one takes the file's gain and base
    // times the colours' shares wherever a mid grey and white have the same share within two parts in 255, and the fit past that.
    const auto shared = [&](const std::uint32_t* live) {
        float mid_was[4], mid_is[4], white_was[4], white_is[4];
        rt_program_evaluate(program.data(), program.size(), 7u, 0.0f, nullptr, mid_was);
        rt_program_evaluate(program.data(), program.size(), 7u, 0.0f, live, mid_is);
        rt_program_evaluate(program.data(), program.size(), 7u, 0.0f, nullptr, white_was, 1.0f);
        rt_program_evaluate(program.data(), program.size(), 7u, 0.0f, live, white_is, 1.0f);
        std::array<float, 6> seen{};  // the file's and the live colour, where the file shows more of it
        bool one = true;
        for (int c = 0; c < 3; ++c) {
            const bool at_white = white_was[c] > mid_was[c];
            seen[c] = at_white ? white_was[c] : mid_was[c];
            seen[c + 3] = at_white ? white_is[c] : mid_is[c];
            const float other = at_white ? mid_was[c] : white_was[c], other_is = at_white ? mid_is[c] : white_is[c];
            const float expected = seen[c] >= 8.0f / 255.0f ? other * std::max(seen[c + 3] / seen[c], 0.0f) : other + seen[c + 3] - seen[c];
            one = one && std::fabs(other_is - expected) <= 2.0f / 255.0f;
        }
        return std::pair(one, seen);
    };
    const auto largest_step = [&](int way, int channel, bool planted) {
        const auto at = [&](int d) {
            int v[3] = {red.c0[0], red.c0[1], red.c0[2]};
            for (int c = 0; c < 3; ++c) {
                v[c] += channel == 3 || channel == c ? way * d : 0;
            }
            return live_of(v[0], v[1], v[2]);
        };
        const auto record_at = [&](const std::array<std::uint32_t, 15>& block) {
            if (planted) {
                const auto [one, seen] = shared(block.data());
                if (one) {
                    return rt_record_live(cooked, seen.data(), seen.data() + 3);
                }
            }
            return rt_record_program(cooked, program.data(), program.size(), 7u, block.data());
        };
        float most = 0.0f;
        for (int d = 0; d < 255; ++d) {
            const auto from = at(d), to = at(d + 1);
            const pbr::SurfaceRecord before = record_at(from), after = record_at(to);
            for (int t = 10; t <= 16; ++t) {  // where the red one's green and blue run from none to whole
                const float texel = static_cast<float>(t) / 16.0f;
                float own_from[4], own_to[4];
                rt_program_evaluate(program.data(), program.size(), 7u, 0.0f, from.data(), own_from, texel);
                rt_program_evaluate(program.data(), program.size(), 7u, 0.0f, to.data(), own_to, texel);
                const std::array<float, 3> x = art(before, texel), y = art(after, texel);
                for (int c = 0; c < 3; ++c) {
                    most = std::max(most, std::fabs(y[c] - x[c]) - std::fabs(own_to[c] - own_from[c]));
                }
            }
        }
        return most * 255.0f;
    };
    float steps = 0.0f, planted_steps = 0.0f;
    for (const int way : {-1, 1}) {
        for (int channel = 0; channel < 4; ++channel) {
            steps = std::max(steps, largest_step(way, channel, false));
            planted_steps = std::max(planted_steps, largest_step(way, channel, true));
        }
    }
    std::cout << "the cap's colour walked by one part in 255: what is shown steps by " << steps << " at the most over its own change (planted, two ways and a bar: "
              << planted_steps << ")\n";
    expect(steps < 8.0f, "no step from one value of the game's to the next, " + std::to_string(steps));
    expect(planted_steps > 8.0f, "planted: two ways and a bar between them are refused");

    // A record of no blend goes by its share of the colours, as rt_record_live has it: no map, or a metal.
    const auto blue = live_of(toads[0].c0[0], toads[0].c0[1], toads[0].c0[2]);
    float was[4], is[4];
    expect(rt_program_evaluate(program.data(), program.size(), 7u, 0.0f, nullptr, was) &&
               rt_program_evaluate(program.data(), program.size(), 7u, 0.0f, blue.data(), is),
           "the blue one's C0 evaluates");
    pbr::SurfaceNumbers bare = s, metal = s;
    bare.texture[0] = pbr::kNoTexture;
    metal.metalness = 1.0f;
    metal.f0_from_art = true;
    for (const pbr::SurfaceNumbers& other : {bare, metal}) {
        const pbr::SurfaceRecord record = pbr::pack_surface(other);
        expect(rt_record_program(record, program.data(), program.size(), 7u, blue.data()) == rt_record_live(record, was, is),
               "no blend: its share of the colours");
    }
    // Wherever the vertex colour is, on the gain or the base alone, on both or on neither: fitted.
    for (const bool on_map : {false, true}) {
        for (const bool on_base : {false, true}) {
            pbr::SurfaceNumbers other = s;
            other.vertex_on_map = on_map;
            other.vertex_on_base = on_base;
            const pbr::SurfaceRecord record = pbr::pack_surface(other);
            expect(!(rt_record_program(record, program.data(), program.size(), 7u, blue.data()) == rt_record_live(record, was, is)),
                   "a blend is fitted, no share of the old colours");
        }
    }
    expect(rt_record_program(cooked, program.data(), kRtProgramHeadWords - 1u, 7u, blue.data()) == cooked,
           "planted: words that are no program change nothing");
}

// A colour the game adds to a picture (an angry Dino Piranha's flowers, a bomb about to burst: the map plus register 0) comes to
// the record's base, whether or not the file's colour had one and with the vertex colour on the map alone; and one it gives to
// the painted highlight alone (a dome's star number) is laid over the paint.
void a_colour_added_to_a_picture() {
    const auto halves = [](int low, int high) {
        return static_cast<std::uint32_t>(static_cast<std::uint16_t>(low)) | static_cast<std::uint32_t>(static_cast<std::uint16_t>(high)) << 16u;
    };
    const auto program_of = [](std::uint32_t stages, std::uint32_t channels) {
        std::vector<std::uint32_t> program(kRtProgramHeadWords + stages * kRtProgramStageWords, 0u);
        program[0] = stages | channels << 16u;
        for (int t = 1; t <= 4; ++t) {
            program[t] = 0x03020100u;
        }
        program[19] = 2u;  // channel 0: the corners' colour, unlit
        for (std::uint32_t n = 0; n < stages; ++n) {
            std::uint32_t* const stage = program.data() + kRtProgramHeadWords + n * kRtProgramStageWords;
            stage[0] = n | 4u << 8u;
            stage[2] = 1u << 16u;
            stage[3] = 0x07070707u;
            stage[4] = 1u << 16u;
        }
        return program;
    };
    std::array<std::uint32_t, 15> red{};
    red[0] = 1u;
    red[1] = halves(51, 0);
    red[2] = halves(-51, 255);
    pbr::SurfaceNumbers s;
    s.gain = {1.0f, 1.0f, 1.0f};
    s.texture[0] = 5u;
    for (const bool vertex : {false, true}) {
        auto added = program_of(1u, vertex ? 1u : 0u);
        added[kRtProgramHeadWords + 1u] = 15u | 8u << 8u | (vertex ? 10u : 12u) << 16u | 2u << 24u;  // the map (times the corners' colour) + C0
        s.vertex_on_map = vertex;
        const pbr::SurfaceRecord cooked = pbr::pack_surface(s);
        const pbr::SurfaceNumbers turned = pbr::unpack_surface(rt_record_program(cooked, added.data(), added.size(), 255u, red.data()));
        expect(std::fabs(turned.base.x - 0.2f) < 0.04f && std::fabs(turned.gain.x - 1.0f) < 0.15f && std::fabs(turned.base.y) < 0.01f &&
                   std::fabs(turned.gain.y - 1.0f) < 0.01f && turned.base.z < -0.05f && !turned.vertex_on_base,
               "the red is added to the picture: gain " + std::to_string(turned.gain.x) + ", base " + std::to_string(turned.base.x));
        float was[4], is[4];
        rt_program_evaluate(added.data(), added.size(), 255u, 0.0f, nullptr, was);
        rt_program_evaluate(added.data(), added.size(), 255u, 0.0f, red.data(), is);
        expect(pbr::unpack_surface(rt_record_live(cooked, was, is)).gain.x > 1.3f, "planted: a share of the colours burns out instead");
    }
    // A bomb about to burst: the map times the corners' colour, doubled, with its red added. Its white was the cook's and more
    // than white, and the red does not take from it.
    {
        auto brass = program_of(1u, 1u);
        brass[kRtProgramHeadWords + 1u] = 15u | 8u << 8u | 10u << 16u | 2u << 24u;
        brass[kRtProgramHeadWords + 2u] = 1u << 12u | 1u << 16u;
        pbr::SurfaceNumbers b;
        b.gain = {2.0f, 2.0f, 2.0f};
        b.texture[0] = 5u;
        b.vertex_on_map = true;
        const pbr::SurfaceNumbers lit = pbr::unpack_surface(rt_record_program(pbr::pack_surface(b), brass.data(), brass.size(), 255u, red.data()));
        expect(lit.base.x > 0.2f && lit.gain.x + lit.base.x > 1.95f && lit.gain.y + lit.base.y < 2.05f,
               "an added red takes none from the map's white: " + std::to_string(lit.gain.x) + " and " + std::to_string(lit.base.x));
    }
    s.vertex_on_map = false;
    auto shown = program_of(1u, 0u);
    shown[kRtProgramHeadWords + 1u] = 15u | 8u << 8u | 12u << 16u | 2u << 24u;  // the map + C0
    const std::array<std::uint32_t, 2> kept = {red[1], red[2]};
    // Dimmed until its white alone is off black: black, with no line through that one texel.
    red[1] = red[2] = halves(-250, -250);
    const pbr::SurfaceNumbers dark = pbr::unpack_surface(rt_record_program(pbr::pack_surface(s), shown.data(), shown.size(), 255u, red.data()));
    expect(dark.gain.x == 0.0f && dark.base.x == 0.0f && dark.gain.z == 0.0f && dark.base.z == 0.0f,
           "a picture the game turns black is black: gain " + std::to_string(dark.gain.x) + ", base " + std::to_string(dark.base.x));
    // White from a fifth of the map on (an eye), and still so: the record stays, no flat line in its place.
    shown[5] = shown[6] = halves(200, 200);
    red[1] = red[2] = halves(230, 230);
    const pbr::SurfaceNumbers eye = pbr::unpack_surface(rt_record_program(pbr::pack_surface(s), shown.data(), shown.size(), 255u, red.data()));
    expect(std::fabs(eye.gain.x - 1.0f) < 0.01f && std::fabs(eye.base.x) < 0.01f, "a white eye keeps its picture: gain " + std::to_string(eye.gain.x) + ", base " + std::to_string(eye.base.x));
    red[1] = kept[0];
    red[2] = kept[1];
    auto number = program_of(2u, 0u);
    number[kRtProgramHeadWords + 1u] = 15u | 8u << 8u | 12u << 16u | 15u << 24u;                       // the map
    number[kRtProgramHeadWords + kRtProgramStageWords + 1u] = 15u | 2u << 8u | 8u << 16u | 0u << 24u;  // + C0 x the painted reflection
    red[1] = halves(255, 0);
    red[2] = halves(0, 255);
    const pbr::SurfaceNumbers fresh = pbr::unpack_surface(rt_record_program(pbr::pack_surface(s), number.data(), number.size(), 1u, red.data()));
    expect(fresh.base.x > 0.15f && std::fabs(fresh.base.y) < 0.01f && std::fabs(fresh.gain.y - 1.0f) < 0.01f,
           "a new star's number is red by its highlight: " + std::to_string(fresh.base.x));
    expect(rt_record_program(pbr::pack_surface(s), number.data(), number.size(), 255u, red.data()) != pbr::pack_surface(s), "the same with the map its own");
    // A Sling Star: nothing but its reflection times the game's colour.
    auto star = program_of(1u, 0u);
    star[kRtProgramHeadWords + 1u] = 15u | 2u << 8u | 8u << 16u | 15u << 24u;
    star[5] = halves(255, 255);
    star[6] = halves(255, 255);
    red[1] = halves(181, 82);
    red[2] = halves(255, 255);
    pbr::SurfaceNumbers gold;
    gold.gain = {0.9f, 0.8f, 0.3f};
    const pbr::SurfaceNumbers violet = pbr::unpack_surface(rt_record_program(pbr::pack_surface(gold), star.data(), star.size(), 0u, red.data()));
    expect(std::fabs(violet.gain.x - 0.9f * 181.0f / 255.0f) < 0.02f && std::fabs(violet.gain.y - 0.8f * 82.0f / 255.0f) < 0.02f && std::fabs(violet.gain.z - 0.3f) < 0.02f,
           "a Sling Star turns with its reflection: " + std::to_string(violet.gain.x) + " " + std::to_string(violet.gain.y));
}

// Bowser's Star Reactor's tube: its corners' colour and register 0 toward register 1 by a painted reflection, then their colour again by a second,
// and a half off. The cook reads the reflections at their level; a register the game moves is taken over from there, not from the near black
// that is left without them.
void a_half_taken_off_for_the_reflections() {
    const auto halves = [](int low, int high) {
        return static_cast<std::uint32_t>(static_cast<std::uint16_t>(low)) | static_cast<std::uint32_t>(static_cast<std::uint16_t>(high)) << 16u;
    };
    std::vector<std::uint32_t> tube(kRtProgramHeadWords + 2u * kRtProgramStageWords, 0u);
    tube[0] = 2u | 1u << 16u;  // two stages, one colour channel
    for (int t = 1; t <= 4; ++t) {
        tube[t] = 0x03020100u;
    }
    tube[5] = halves(-60, 57);
    tube[6] = halves(-60, 0);
    tube[7] = halves(-24, 150);
    tube[8] = halves(33, 0);
    tube[19] = 2u;  // channel 0: the corners' colour, unlit
    std::uint32_t* stage = tube.data() + kRtProgramHeadWords;
    for (std::uint32_t n = 0; n < 2u; ++n, stage += kRtProgramStageWords) {
        stage[0] = 0u | 4u << 8u;
        stage[1] = n == 0u ? 2u | 4u << 8u | 8u << 16u | 10u << 24u : 15u | 10u << 8u | 8u << 16u | 0u << 24u;
        stage[2] = (n == 0u ? 0u : 2u << 8u) | 1u << 16u;
        stage[3] = 0x07070707u;
        stage[4] = 1u << 16u;
    }
    expect(rt_program_sunk(tube.data(), tube.size(), 0u) && !rt_program_sunk(tube.data(), tube.size(), 1u), "the tube takes a half off for its map");
    std::vector<std::uint32_t> whole = tube;
    whole[kRtProgramHeadWords + kRtProgramStageWords + 2u] = 1u << 16u;
    expect(!rt_program_sunk(whole.data(), whole.size(), 0u) && !rt_program_sunk(tube.data(), kRtProgramHeadWords, 0u), "none taken off, and no program");
    std::array<std::uint32_t, 15> moved{};
    moved[0] = 1u;
    moved[1] = halves(-60, 87);
    moved[2] = halves(-60, 0);
    float file[4], live[4], bare[4];
    expect(rt_program_evaluate(tube.data(), tube.size(), 0u, 0.25f, nullptr, file) && rt_program_evaluate(tube.data(), tube.size(), 0u, 0.25f, moved.data(), live) &&
               rt_program_evaluate(tube.data(), tube.size(), 0u, 0.0f, nullptr, bare) && bare[1] < 0.6f * file[1],
           "the tube evaluates, far darker without its reflections");
    pbr::SurfaceNumbers s;
    s.gain = {file[0], file[1], file[2]};
    s.roughness = 0.5f;
    const pbr::SurfaceNumbers turned = pbr::unpack_surface(rt_record_program(pbr::pack_surface(s), tube.data(), tube.size(), 0u, moved.data()));
    expect(std::fabs(turned.gain.y + turned.base.y - live[1]) < 0.02f,
           "the tube's green goes where the game sets it: " + std::to_string(turned.gain.y + turned.base.y) + " for " + std::to_string(live[1]));
}

// A tree stump's top is 2 (C0 + map times vertex). Its file holds the C0 of a pressed one, (50, -60, -60), and the game gives (0, 0, 0)
// at rest: the map's own colour. By shares of the file's colours a tan top was mint green.
void a_register_added_under_the_corners() {
    const auto halves = [](int low, int high) {
        return static_cast<std::uint32_t>(static_cast<std::uint16_t>(low)) | static_cast<std::uint32_t>(static_cast<std::uint16_t>(high)) << 16u;
    };
    std::vector<std::uint32_t> top(kRtProgramHeadWords + kRtProgramStageWords, 0u);
    top[0] = 1u | 1u << 16u;  // one stage, one colour channel
    for (int t = 1; t <= 4; ++t) {
        top[t] = 0x03020100u;
    }
    top[5] = halves(50, -60);
    top[6] = halves(-60, 0);
    top[19] = 2u;  // channel 0: the corners' colour, unlit
    std::uint32_t* const stage = top.data() + kRtProgramHeadWords;
    stage[0] = 4u << 8u;
    stage[1] = 15u | 8u << 8u | 10u << 16u | 2u << 24u;  // zero, the map, the corners, C0
    stage[2] = 1u << 12u | 1u << 16u;                    // added, doubled, clamped
    stage[3] = 0x07070707u;
    stage[4] = 1u << 16u;
    std::array<std::uint32_t, 15> rest{};
    rest[0] = 1u;
    pbr::SurfaceNumbers s;  // as the cook fitted the file's
    s.gain = {0.184f, 1.613f, 0.685f};
    s.base = {0.845f, -0.321f, -0.110f};
    s.roughness = 0.7f;
    s.texture[0] = 5u;
    s.texture[3] = 5u;
    s.vertex_on_map = true;
    const pbr::SurfaceRecord cooked = pbr::pack_surface(s);
    const float map_and_corner[3] = {0.45f, 0.35f, 0.2f};  // tan
    const auto shown = [&](const pbr::SurfaceRecord& record) {
        const pbr::SurfaceNumbers n = pbr::unpack_surface(record);
        return std::array<float, 3>{n.gain.x * map_and_corner[0] + n.base.x, n.gain.y * map_and_corner[1] + n.base.y, n.gain.z * map_and_corner[2] + n.base.z};
    };
    const std::array<float, 3> turned = shown(rt_record_program(cooked, top.data(), top.size(), 255u, rest.data()));
    for (int c = 0; c < 3; ++c) {
        expect(std::fabs(turned[c] - 2.0f * map_and_corner[c]) < 0.13f, "the stump's top at rest, channel " + std::to_string(c) + ": " + std::to_string(turned[c]));
    }
    float was[4], is[4];
    expect(rt_program_evaluate(top.data(), top.size(), 255u, 0.0f, nullptr, was) && rt_program_evaluate(top.data(), top.size(), 255u, 0.0f, rest.data(), is),
           "the stump's top evaluates");
    const std::array<float, 3> shared = shown(rt_record_live(cooked, was, is));
    expect(shared[1] > shared[0] + 0.1f, "planted: by shares the top is green");

    // Its bark: a dark grey map, so the record's line runs on to twice white, where the screen cuts the program's. The cook
    // changed nothing of it, and the fit has to say so: read at white it was lifted 2.3 times, salmon for brown.
    top[5] = halves(40, 10);
    top[6] = 0u;
    s.gain = {2.004f, 2.035f, 3.241f};
    s.base = {0.313f, 0.070f, -0.094f};
    const pbr::SurfaceNumbers bark = pbr::unpack_surface(rt_record_program(pbr::pack_surface(s), top.data(), top.size(), 255u, rest.data()));
    const float grain[3] = {0.18f, 0.12f, 0.08f};  // the map times the corners
    const float is_shown[3] = {bark.gain.x * grain[0] + bark.base.x, bark.gain.y * grain[1] + bark.base.y, bark.gain.z * grain[2] + bark.base.z};
    for (int c = 0; c < 3; ++c) {
        expect(std::fabs(is_shown[c] - 2.0f * grain[c]) < 0.06f, "the stump's bark at rest, channel " + std::to_string(c) + ": " + std::to_string(is_shown[c]));
    }
}

// A Gearmo's body: twice its atlas in its light over register 0, and its soot taken off by a second map. The game sets the
// file's yellow register for a pink one: the atlas stays in it.
void a_body_under_soot() {
    const auto halves = [](int low, int high) {
        return static_cast<std::uint32_t>(static_cast<std::uint16_t>(low)) | static_cast<std::uint32_t>(static_cast<std::uint16_t>(high)) << 16u;
    };
    std::vector<std::uint32_t> body(kRtProgramHeadWords + 2u * kRtProgramStageWords, 0u);
    body[0] = 2u | 1u << 16u;
    for (int t = 1; t <= 4; ++t) {
        body[t] = 0x03020100u;
    }
    body[5] = halves(45, 40);
    body[6] = halves(-31, 0);
    body[9] = halves(1023, 1023);
    body[10] = halves(1023, 255);
    body[19] = 2u;
    std::uint32_t* const paint = body.data() + kRtProgramHeadWords;
    std::uint32_t* const soot = paint + kRtProgramStageWords;
    paint[0] = 0u | 4u << 8u;
    paint[1] = 15u | 8u << 8u | 10u << 16u | 2u << 24u;  // the atlas by the corners' colour, over C0
    paint[2] = 1u << 12u | 1u << 16u;
    soot[0] = 1u | 4u << 8u;
    soot[1] = 15u | 6u << 8u | 8u << 16u | 0u << 24u;  // white by the soot's map, off what is there
    soot[2] = 1u | 1u << 16u;
    for (std::uint32_t* const stage : {paint, soot}) {
        stage[3] = 0x07070707u;
        stage[4] = 1u << 16u;
    }
    std::array<std::uint32_t, 15> pink{};
    pink[0] = 1u;
    pink[1] = halves(50, -5);
    pink[2] = halves(-5, 0);
    pbr::SurfaceNumbers s;  // the yellow one as cooked
    s.gain = {1.840f, 1.879f, 0.611f};
    s.base = {0.372f, 0.329f, -0.051f};
    s.vertex_on_map = true;
    s.texture[0] = s.texture[3] = 0x26fu;
    const pbr::SurfaceNumbers n = pbr::unpack_surface(rt_record_program(pbr::pack_surface(s), body.data(), body.size(), 7u, pink.data()));
    const auto shown = [&n](float seen) {
        return std::array<float, 3>{n.gain.x * seen + n.base.x, n.gain.y * seen + n.base.y, n.gain.z * seen + n.base.z};
    };
    const std::array<float, 3> at = shown(0.25f);
    expect(at[0] > 0.7f && at[1] > 0.3f && at[2] > 0.3f && at[1] < 0.6f,
           "a pink body: " + std::to_string(at[0]) + " " + std::to_string(at[1]) + " " + std::to_string(at[2]));
}

// A Starshroom's hull, C0 to C1 by a map and the corners' colour less a half, twice: black at their mid grey. The game makes the
// file's red one light green, as bright as the red was.
void a_hull_cut_at_grey_corners() {
    const auto halves = [](int low, int high) {
        return static_cast<std::uint32_t>(static_cast<std::uint16_t>(low)) | static_cast<std::uint32_t>(static_cast<std::uint16_t>(high)) << 16u;
    };
    std::vector<std::uint32_t> hull(kRtProgramHeadWords + 2u * kRtProgramStageWords, 0u);
    hull[0] = 2u | 1u << 16u;  // two stages, one colour channel: the corners'
    for (int t = 1; t <= 4; ++t) {
        hull[t] = 0x03020100u;
    }
    hull[5] = halves(220, 50);
    hull[6] = halves(30, 255);
    hull[7] = halves(121, 32);
    hull[8] = halves(36, 255);
    hull[19] = 2u;
    std::uint32_t* const first = hull.data() + kRtProgramHeadWords;
    std::uint32_t* const second = first + kRtProgramStageWords;
    first[0] = 1u | 4u << 8u;                              // its light and dark, the corners
    first[1] = 2u | 4u << 8u | 8u << 16u | 10u << 24u;     // C0 to C1 by the map, over the corners' colour
    second[0] = 0u | 4u << 8u;                             // its painted reflection
    second[1] = 15u | 10u << 8u | 8u << 16u | 0u << 24u;   // times the corners' colour, over what is there
    for (std::uint32_t* const stage : {first, second}) {
        stage[2] = 2u << 8u | 1u << 16u;  // less a half, held to 0 and 1
        stage[3] = 0x07070707u;
        stage[4] = 1u << 16u;
    }
    std::array<std::uint32_t, 15> green{};
    green[0] = 3u;
    green[1] = halves(80, 220);
    green[2] = halves(60, 255);
    green[3] = halves(52, 121);
    green[4] = halves(56, 255);
    pbr::SurfaceNumbers s;  // the hull as cooked
    s.gain = {1.233f, 0.681f, 0.599f};
    s.base = {-0.231f, -0.274f, -0.250f};
    s.vertex_on_map = true;
    s.coat = 1.0f;
    const pbr::SurfaceRecord cooked = pbr::pack_surface(s);
    const pbr::SurfaceNumbers n = pbr::unpack_surface(rt_record_program(cooked, hull.data(), hull.size(), 0u, green.data()));
    const float shown[3] = {n.gain.x + n.base.x, n.gain.y + n.base.y, n.gain.z + n.base.z};
    expect(shown[1] > 0.95f && shown[0] > 0.08f && shown[0] < 0.3f && shown[2] > 0.05f && shown[2] < 0.25f,
           "a light green hull: " + std::to_string(shown[0]) + " " + std::to_string(shown[1]) + " " + std::to_string(shown[2]));
    std::array<std::uint32_t, 15> red{};
    red[0] = 3u;
    red[1] = halves(220, 50);
    red[2] = halves(30, 255);
    red[3] = halves(121, 32);
    red[4] = halves(36, 255);
    expect(rt_record_program(cooked, hull.data(), hull.size(), 0u, red.data()) == cooked, "the file's own colours: the record as it is");
}

// A warp pipe's painted reflection leads from register 0, near black, to register 1, its colour, and the game sets both: the
// tracer has the colour at the reflection's own level, as the cook has the file's, and not the dark end's.
void a_ramp_between_two_colours() {
    const auto halves = [](int low, int high) {
        return static_cast<std::uint32_t>(static_cast<std::uint16_t>(low)) | static_cast<std::uint32_t>(static_cast<std::uint16_t>(high)) << 16u;
    };
    const auto program_of = [&](const int (&c0)[3], const int (&c1)[3], std::uint32_t operands) {
        std::vector<std::uint32_t> program(kRtProgramHeadWords + kRtProgramStageWords, 0u);
        program[0] = 1u;  // one stage, no colour channel
        for (int t = 1; t <= 4; ++t) {
            program[t] = 0x03020100u;
        }
        program[5] = halves(c0[0], c0[1]);
        program[6] = halves(c0[2], 0);
        program[7] = halves(c1[0], c1[1]);
        program[8] = halves(c1[2], 0);
        std::uint32_t* const stage = program.data() + kRtProgramHeadWords;
        stage[1] = operands;
        stage[2] = 1u << 12u | 1u << 16u;  // added, doubled, clamped
        stage[3] = 0x07070707u;
        stage[4] = 1u << 16u;
        return program;
    };
    constexpr std::uint32_t kRampOperands = 2u | 4u << 8u | 8u << 16u | 15u << 24u;  // C0, C1, the map, zero
    constexpr int kFile[2][3] = {{30, 0, 5}, {104, 53, 0}};
    const auto pipe = program_of(kFile[0], kFile[1], kRampOperands);
    expect(rt_program_ramp(pipe.data(), pipe.size(), 0u) && !rt_program_ramp(pipe.data(), pipe.size(), 1u), "the pipe's stage is a ramp by its own map");
    const auto added = program_of(kFile[0], kFile[1], 15u | 8u << 8u | 8u << 16u | 2u << 24u);
    expect(!rt_program_ramp(added.data(), added.size(), 0u), "a map added to a colour is no ramp");
    const auto held = program_of(kFile[0], kFile[1], 2u | 0u << 8u | 8u << 16u | 15u << 24u);
    expect(rt_program_ramp(held.data(), held.size(), 0u) == false, "a mix with an earlier stage's colour is no ramp");

    // The game's green pipe: both registers.
    std::array<std::uint32_t, 15> green{};
    green[0] = 3u;
    green[1] = halves(0, 30);
    green[2] = halves(5, 0);
    green[3] = halves(20, 104);
    green[4] = halves(30, 0);
    float file[4], live[4], dark_file[4], dark_live[4];
    expect(rt_program_evaluate(pipe.data(), pipe.size(), 0u, 0.5f, nullptr, file) && rt_program_evaluate(pipe.data(), pipe.size(), 0u, 0.5f, green.data(), live) &&
               rt_program_evaluate(pipe.data(), pipe.size(), 0u, 0.0f, nullptr, dark_file) &&
               rt_program_evaluate(pipe.data(), pipe.size(), 0u, 0.0f, green.data(), dark_live),
           "the ramp evaluates");
    pbr::SurfaceNumbers s;
    s.gain = {file[0], file[1], file[2]};
    s.roughness = 0.18f;
    const pbr::SurfaceNumbers turned = pbr::unpack_surface(rt_record_program(pbr::pack_surface(s), pipe.data(), pipe.size(), 0u, green.data()));
    const float shown[3] = {turned.gain.x + turned.base.x, turned.gain.y + turned.base.y, turned.gain.z + turned.base.z};
    for (int c = 0; c < 3; ++c) {
        expect(std::fabs(shown[c] - live[c]) < 0.02f, "the green pipe has the ramp's middle, channel " + std::to_string(c) + ": " + std::to_string(shown[c]) +
                                                          " for " + std::to_string(live[c]) + ", its dark end " + std::to_string(dark_live[c]));
    }
    // A metal keeps the end its real reflection lies over, and so does a plate that only pales toward its edge.
    pbr::SurfaceNumbers metal = s;
    metal.metalness = 1.0f;
    metal.f0_from_art = true;
    const pbr::SurfaceRecord iron = pbr::pack_surface(metal);
    expect(rt_record_program(iron, pipe.data(), pipe.size(), 0u, green.data()) == rt_record_live(iron, dark_file, dark_live), "a metal goes by the first colour");
    constexpr int kPlate[2][3] = {{80, 32, 4}, {97, 68, 72}};
    const auto plate = program_of(kPlate[0], kPlate[1], kRampOperands);
    float plate_file[4], plate_live[4];
    expect(rt_program_evaluate(plate.data(), plate.size(), 0u, 0.0f, nullptr, plate_file) &&
               rt_program_evaluate(plate.data(), plate.size(), 0u, 0.0f, green.data(), plate_live),
           "the plate evaluates");
    const pbr::SurfaceRecord orange = pbr::pack_surface(s);
    expect(rt_record_program(orange, plate.data(), plate.size(), 0u, green.data()) == rt_record_live(orange, plate_file, plate_live),
           "a plate that pales goes by its first colour");
}

// Rainbow Mario (InvincibleMario Body1_v as cooked): C0 + C0 x his first map, + his second, both grey; the record his
// register's red alone, no picture. InvincibleMario.brk turns C0 through the rainbow.
void a_plain_colour_under_grey_maps() {
    std::vector<std::uint32_t> program = {
        0x50010002u, 0x03020100u, 0x03020100u, 0x03020100u, 0x03020100u, 0x000000A0u, 0x00FF0000u, 0u,          0x00FF0000u, 0u,
        0x00FF0000u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFF6A6A6Au, 0xFF6A6A6Au, 0x32323232u, 0u,          0x102u,
        0xFF000000u, 0xFF000000u, 0xFF808080u, 0xFF808080u, 0xFF808080u, 0xFF808080u, 0xFF808080u, 0xFF808080u,
        0x0C000400u, 0x0202080Fu, 0x1C010000u, 0x07050407u, 0u,          0x0C000401u, 0x00080C0Fu, 0x1C010000u, 0x07050707u, 0x00010000u};
    pbr::SurfaceNumbers s;
    s.gain = {160.0f / 255.0f, 0.0f, 0.0f};
    s.base = {0.0f, 0.0f, 0.0f};
    s.pulse = true;
    const pbr::SurfaceRecord cooked = pbr::pack_surface(s);
    constexpr int kHues[4][3] = {{0, 180, 0}, {150, 150, 0}, {10, 150, 150}, {20, 20, 200}};
    for (const auto& hue : kHues) {
        std::array<std::uint32_t, 15> live{};
        live[0] = 1u;  // C0
        live[1] = static_cast<std::uint32_t>(hue[0]) | static_cast<std::uint32_t>(hue[1]) << 16u;
        live[2] = static_cast<std::uint32_t>(hue[2]) | 255u << 16u;
        for (const std::uint32_t env : {0u, 1u, 255u}) {  // whichever of the two the cook named his reflection
            const pbr::SurfaceNumbers turned = pbr::unpack_surface(rt_record_program(cooked, program.data(), program.size(), env, live.data()));
            const float shown[3] = {turned.gain.x + turned.base.x, turned.gain.y + turned.base.y, turned.gain.z + turned.base.z};
            for (int c = 0; c < 3; ++c) {
                expect(std::fabs(shown[c] - static_cast<float>(hue[c]) / 255.0f) < 0.01f,
                       "the record is his register as it is now, channel " + std::to_string(c) + ": " + std::to_string(shown[c]) + " for " +
                           std::to_string(hue[c]) + " of 255, reflection " + std::to_string(env));
            }
        }
    }
    // A plain colour cooked at its map's mid grey is still measured there.
    pbr::SurfaceNumbers mid = s;
    float was[4], is[4];
    std::array<std::uint32_t, 15> dim{};
    dim[0] = 1u;
    dim[1] = 80u;
    dim[2] = 255u << 16u;
    program[0] = 0x50010001u;  // the first stage alone: C0 + C0 x the map
    expect(rt_program_evaluate(program.data(), program.size(), 255u, 0.0f, nullptr, was) && rt_program_evaluate(program.data(), program.size(), 255u, 0.0f, dim.data(), is),
           "his first stage evaluates");
    mid.gain = {was[0], was[1], was[2]};
    const pbr::SurfaceRecord bright = pbr::pack_surface(mid);
    expect(rt_record_program(bright, program.data(), program.size(), 255u, dim.data()) == rt_record_live(bright, was, is), "one share of the whole stays one");
}

// The spin lever's base (SpinLeverSwitch Bolt03_v(2) as cooked: C0 x the vertex colour x its map, plus a highlight; the record
// its C0 as gain, teal). SpinLeverSwitch on.brk turns C0 from (0, 210, 150) to (255, 80, 0): a red the record holds nothing
// of, which no share of it can give. The planted one takes the gain times the colours' shares here too: red stays 0.
void a_hue_the_record_lacks() {
    const std::vector<std::uint32_t> program = {
        0x50050003u, 0x03020100u, 0x03020100u, 0x03020100u, 0x03020100u, 0x00D20000u, 0x00FF0096u, 0x00000000u, 0x01700000u, 0x00FF00FFu,
        0x00FF00FFu, 0xB4000000u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFCBCBCBu, 0xFFCBCBCBu, 0xC3646464u, 0x00000000u, 0x00E00172u,
        0xFFA9A3B6u, 0xFF000000u, 0xFF808080u, 0xFF808080u, 0xFF808080u, 0xFF808080u, 0xFF808080u, 0xFF808080u, 0x0C0004FFu, 0x0F0A020Eu,
        0x1C010000u, 0x07050706u, 0x00011000u, 0x0C000400u, 0x0108000Fu, 0x1C010000u, 0x07040507u, 0x00010000u, 0x0D000401u, 0x00080E0Fu,
        0x1C010000u, 0x07070700u, 0x00000000u};
    pbr::SurfaceNumbers s;
    s.gain = {0.0f, 210.0f / 255.0f, 150.0f / 255.0f};
    s.base = {0.0f, 0.0f, 0.0f};
    s.vertex_on_map = true;
    s.texture[0] = 5u;
    const pbr::SurfaceRecord cooked = pbr::pack_surface(s);
    const auto live_of = [](std::uint32_t r, std::uint32_t g, std::uint32_t b) {
        std::array<std::uint32_t, 15> live{};
        live[0] = 1u;  // C0
        live[1] = r | g << 16u;
        live[2] = b | 255u << 16u;
        return live;
    };
    const auto at_file = live_of(0u, 210u, 150u), orange = live_of(255u, 80u, 0u), dim = live_of(0u, 105u, 75u);
    const auto turned = [&](const std::array<std::uint32_t, 15>& live) {
        return rt_record_program(cooked, program.data(), program.size(), 1u, live.data());
    };
    const auto near = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
    expect(turned(at_file) == cooked, "the file's own C0: the record as it is");
    const pbr::SurfaceNumbers lit = pbr::unpack_surface(turned(orange));
    expect(near(lit.gain.x, 1.0f) && near(lit.gain.y, 80.0f / 255.0f) && near(lit.gain.z, 0.0f) && near(lit.base.x, 0.0f) &&
               near(lit.base.y, 0.0f) && near(lit.base.z, 0.0f),
           "the teal lever turned orange is orange: " + std::to_string(lit.gain.x) + " " + std::to_string(lit.gain.y) + " " +
               std::to_string(lit.gain.z));
    const pbr::SurfaceNumbers faded = pbr::unpack_surface(turned(dim));
    expect(near(faded.gain.x, 0.0f) && near(faded.gain.y, 105.0f / 255.0f) && near(faded.gain.z, 75.0f / 255.0f),
           "one only dimmed keeps its share: " + std::to_string(faded.gain.y) + " " + std::to_string(faded.gain.z));
}

// An electric rail's light (electricrail SparkMat as cooked, ElectricRail.brk): the file holds the red rail's two colours, and the game gives
// a yellow one both of its own. Its light is what the rail then shows: yellow-green, no red and no blue.
void a_glow_of_two_colours() {
    std::vector<std::uint32_t> program(kRtProgramHeadWords + kRtProgramStageWords, 0u);
    const auto halves = [](int low, int high) {
        return static_cast<std::uint32_t>(static_cast<std::uint16_t>(low)) | static_cast<std::uint32_t>(static_cast<std::uint16_t>(high)) << 16u;
    };
    program[0] = 0x50010001u;
    for (std::uint32_t n = 1; n < 5u; ++n) {
        program[n] = 0x03020100u;
    }
    const auto colours = [&](std::uint32_t* at, const int (&c0)[3], const int (&c2)[3]) {
        at[0] = halves(c0[0], c0[1]), at[1] = halves(c0[2], 255), at[4] = halves(c2[0], c2[1]), at[5] = halves(c2[2], 255);
    };
    colours(program.data() + 5u, {120, 64, 0}, {100, 100, 80});
    program[7] = program[8] = halves(255, 255);
    // Stage: 4 (C2 x the map + C0 - 1/2), its alpha the map's.
    program[28] = 0x0C000400u;
    program[29] = 0x0208060Fu;
    program[30] = 0x1C012200u;
    program[31] = 0x07070704u;
    const auto shown = [&](const std::uint32_t* live, float at) {
        float c[4]{};
        expect(rt_program_evaluate(program.data(), program.size(), 255u, 0.0f, live, c, at), "the rail's stage evaluates");
        return std::array<float, 3>{std::clamp(c[0], 0.0f, 1.0f), std::clamp(c[1], 0.0f, 1.0f), std::clamp(c[2], 0.0f, 1.0f)};
    };
    const std::array<float, 3> red = shown(nullptr, 0.75f);
    expect(std::fabs(red[0] - 1.0f) < 1e-3f && std::fabs(red[1] - 4.0f * (0.75f * 100.0f / 255.0f + 64.0f / 255.0f - 128.0f / 255.0f)) < 0.02f && red[2] == 0.0f,
           "the file's colours: a red rail, " + std::to_string(red[0]) + " " + std::to_string(red[1]) + " " + std::to_string(red[2]));
    const float glow[4] = {1.0f, 0.0f, 0.0f, 10.0f};  // as cooked: what it shows over its map's mean
    std::array<std::uint32_t, 16> live{};
    live[0] = 5u;  // C0 and C2 are the draw's
    colours(live.data() + 1u, {45, 120, 20}, {140, 70, 20});
    float colour[3], strength = 0.0f;
    expect(rt_program_glow(program.data(), program.size(), 255u, live.data(), glow, colour, strength), "two colours changed: read by the program");
    expect(colour[1] == 1.0f && colour[0] > 0.15f && colour[0] < 0.9f && colour[2] == 0.0f && strength > 0.3f * glow[3] && strength <= glow[3],
           "a yellow-green light: " + std::to_string(colour[0]) + " " + std::to_string(colour[1]) + " " + std::to_string(colour[2]) + ", " + std::to_string(strength));
    // By its first colour alone, as before: red still leads, and blue came in.
    RtLook look;
    std::copy_n(glow, 4u, look.glow);
    look.glow_cooked_known = rt_row_colour(program.data() + kRtProgramValuesWord, 1u, look.glow_cooked);
    float one[3], before[3];
    expect(rt_row_colour(live.data() + 1u, 1u, one) && rt_live_glow(look, one, before) > 0.0f && before[0] == 1.0f && before[2] > 0.1f, "one colour alone lit it wrong");
    // The red rail keeps the cooked light, and one colour changed alone is rt_live_glow's.
    colours(live.data() + 1u, {120, 64, 0}, {100, 100, 80});
    expect(!rt_program_glow(program.data(), program.size(), 255u, live.data(), glow, colour, strength), "the file's own colours: as cooked");
    colours(live.data() + 1u, {45, 120, 20}, {100, 100, 80});
    expect(!rt_program_glow(program.data(), program.size(), 255u, live.data(), glow, colour, strength), "one colour changed: as before");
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

// Every gem goes by one rule (rt_gem): a clear one keeps a tint that is seen and takes its row's hue, or its record's where the row
// says none.
void a_clear_gem_is_clear_with_a_tint() {
    pbr::SurfaceNumbers s;
    s.gain = {0.188f, 0.503f, 0.0f};
    const pbr::SurfaceRecord green = pbr::pack_surface(s);
    const std::uint32_t glass = kRtmtGlass | 13u << 16u;
    expect(rt_is_gem(glass, 78u << 12u) && rt_is_gem(glass, 55u << 12u), "a gem by its index");
    expect(!rt_is_gem(glass, 50u << 12u) && !rt_is_gem(glass, 31u << 12u) && !rt_is_gem(kRtmtWater | 13u << 16u, 78u << 12u), "a window, ice and water are none");
    const auto worn = [&](std::uint32_t colour, pbr::SurfaceRecord record) {
        std::uint32_t index = 78u << 12u | 25u, optics = 17u << 16u | 255u;
        const pbr::SurfaceRecord before = record;
        rt_gem(false, colour, index, optics, record);
        expect(record == before, "a clear gem's record is its own");
        expect((index >> 12u & 255u) == kRtGemIndex && (index & 255u) == std::uint32_t(std::lround(kRtGemClear.tint * kRtGemShown * 255.0f)), "the one tint");
        expect((optics >> 8u & 255u) == std::uint32_t(std::lround(kRtGemClear.body * 254.0f)) + 1u && (optics & 255u) == 255u && optics >> 16u == 17u,
               "the one body, its way through and its shine kept");
        return colour;
    };
    // By its row's tint keep: a cage's, a capsule's and a stone of no keep the same share of the one tint, a crystal box's more, Space Junk's whole.
    // Planted: the law's tint for every row, by which no row's keep was seen.
    const auto kept = [&](float keep) {
        std::uint32_t colour = 0x147F7F7Fu, index = 78u << 12u | static_cast<std::uint32_t>(std::lround(keep * 255.0f)), optics = 17u << 16u | 255u;
        pbr::SurfaceRecord record = green;
        rt_gem(false, colour, index, optics, record);
        return static_cast<float>(index & 255u) / 255.0f / kRtGemClear.tint;
    };
    expect(std::abs(kept(0.10f) - 0.7f) < 0.02f && kept(0.06f) == kept(0.0f) && std::abs(kept(0.0f) - 0.7f) < 0.01f, "a holding crystal shows 0.7 of its tint");
    expect(std::abs(kept(0.12f) - 0.85f) < 0.02f && std::abs(kept(0.145f) - 1.0f) < 0.01f && kept(0.5f) > 1.4f, "a box shows more, Space Junk's all, a dyed stone its own");
    const std::uint32_t plain = 0x147F7F7Fu, hue = worn(plain, green);
    expect((hue & 255u) >= 93u && (hue & 255u) <= 97u && (hue >> 8u & 255u) == 255u && (hue >> 16u & 255u) == 0u && hue >> 24u == 0x14u,
           "a plain gem wears its record's hue, its brightest channel whole, its thickness kept");
    expect(worn(0x1433C8FFu, green) == 0x1433C8FFu, "a row with a colour of its own keeps it");
    expect(worn(0x14FFFFFFu, green) == 0x14FFFFFFu, "a white row is left to the pixel's paint");
    {
        std::uint32_t colour = 0x14FFFFFFu, index = 78u << 12u | 255u, optics = 255u;
        pbr::SurfaceRecord dyed = green;
        rt_gem(false, colour, index, optics, dyed);
        expect(colour == hue, "but a stone that keeps its own hue (a Star Bit) wears its record's, never its painted highlight's");
        std::uint32_t shell = 0x147F7F7Fu, shell_index = 78u << 12u | 25u, hollow = 255u | kRtGemHollow;
        rt_gem(false, shell, shell_index, hollow, dyed);
        expect(hollow == (255u | kRtGemHollow), "a hollow shell has no body");
    }
    const std::uint32_t maps[5] = {7u, pbr::kNoTexture, pbr::kNoTexture, pbr::kNoTexture, pbr::kNoHeight};
    expect(worn(plain, pbr::with_maps(green, maps)) == plain, "a gem with a map takes its colour from the pixel");
    s.transport = pbr::Transport::Solid;
    s.through = {0.15f, 0.65f, 0.6f};
    const std::uint32_t passed = worn(plain, pbr::pack_surface(s));
    expect((passed & 255u) >= 57u && (passed & 255u) <= 61u && (passed >> 8u & 255u) == 255u && (passed >> 16u & 255u) >= 233u && (passed >> 16u & 255u) <= 238u,
           "what its record lets through stands before its gain");
    expect(worn(0x1433C8FFu, pbr::pack_surface(s)) == (passed & 0xFFFFFFu | 0x14000000u), "and before its row's colour");
    s.gain = {0.503f, 0.503f, 0.503f};
    s.through = {0.5f, 0.5f, 0.5f};
    expect(worn(plain, pbr::pack_surface(s)) == plain, "a record of no hue leaves the gem clear");
}

// Glass whose record lets a hue through takes it as a clear gem does; a window, ice, water and a gem are left as they are.
void glass_takes_its_records_hue() {
    pbr::SurfaceNumbers s;
    s.transport = pbr::Transport::Solid;
    s.through = {1.0f, 0.8f, 0.2f};
    const pbr::SurfaceRecord gold = pbr::pack_surface(s);
    s.through = {0.95f, 0.971f, 0.959f};
    const pbr::SurfaceRecord window = pbr::pack_surface(s);
    const std::uint32_t glass = kRtmtGlass | 13u << 16u;
    const auto left = [&](std::uint32_t look, std::uint32_t ior, const pbr::SurfaceRecord& record) {
        std::uint32_t colour = 0x14FFFFFFu, index = ior << 12u | 38u;
        rt_glass_hue(look, colour, index, record);
        return colour == 0x14FFFFFFu && index == (ior << 12u | 38u);
    };
    expect(left(glass, 50u, window) && left(glass, 31u, gold) && left(glass, 33u, gold) && left(glass, 78u, gold) && left(kRtmtWater, 50u, gold),
           "no hue, or no glass");
    std::uint32_t colour = 0x14FFFFFFu, index = 1u << 31u | 50u << 12u | 38u;
    rt_glass_hue(glass, colour, index, gold);
    expect((colour & 255u) == 255u && (colour >> 8u & 255u) >= 202u && (colour >> 8u & 255u) <= 206u && (colour >> 16u & 255u) >= 49u &&
               (colour >> 16u & 255u) <= 53u && colour >> 24u == 0x14u,
           "a star ball is gold");
    expect(index == (1u << 31u | 50u << 12u | 254u), "all of it, its index and marks kept");
}

// A gem drawn solid (a Star Bit, a door's jewel) is dyed through for the eye, and to every ray a polished stone of its colour.
void a_gem_drawn_solid_is_dyed_through() {
    pbr::SurfaceNumbers s;
    s.gain = {0.188f, 0.503f, 0.0f};
    s.transport = pbr::Transport::Solid;
    s.through = {0.5f, 0.5f, 0.5f};
    s.ior = 1.55f;  // a Star Bit as cooked: the gem substance, a body 40 units deep
    s.depth = 40.0f;
    std::uint32_t colour = 0x14FFFFFFu, index = 55u << 12u | 153u, optics = 255u;
    pbr::SurfaceRecord record = pbr::pack_surface(s);
    rt_gem(true, colour, index, optics, record);
    expect((colour & 255u) >= 93u && (colour & 255u) <= 97u && (colour >> 8u & 255u) == 255u && (colour >> 16u & 255u) == 0u, "the hue the game gives it");
    expect(index == (kRtGemIndex << 12u | 255u) && (optics >> 8u & 255u) == std::uint32_t(std::lround(kRtGemDyed.body * 254.0f)) + 1u, "dyed through");
    std::uint32_t faded = 0x14BBBBBBu, faded_index = 78u << 12u | 255u, faded_optics = 255u;
    const pbr::SurfaceRecord blended = pbr::pack_surface(s);
    pbr::SurfaceRecord kept = blended;
    rt_gem(false, faded, faded_index, faded_optics, kept);
    expect(faded == colour && (faded_index & 255u) >= 240u && (faded_index & 255u) < 255u && faded_optics >> 8u == optics >> 8u, "a fading one is dyed as deep");
    expect(std::memcmp(&kept, &blended, sizeof(kept)) == 0, "and stays a body the rays pass");
    // The rolling rock's ruby: its row's small body makes it deep. A Star Bit's row (0.12) and one that names no body are not.
    for (const auto& [row_body, law] : {std::pair{14u, kRtGemDeep}, std::pair{31u, kRtGemDyed}, std::pair{0u, kRtGemDyed}}) {
        std::uint32_t stone = 0x14BBBBBBu, stone_index = 78u << 12u | 255u, stone_optics = row_body << 8u | 255u;
        pbr::SurfaceRecord own = blended;
        rt_gem(false, stone, stone_index, stone_optics, own);
        expect((stone_optics >> 8u & 255u) == std::uint32_t(std::lround(law.body * 254.0f)) + 1u && (stone_index & 255u) >= 240u, "a stone of the body its row marks");
    }
    const pbr::SurfaceNumbers made = pbr::unpack_surface(record);
    expect(made.transport == pbr::Transport::Opaque && made.through.x == 0.0f && made.depth == 0.0f && made.roughness < 0.1f,
           "opaque and polished");
    expect(std::fabs(made.gain.x - 0.188f) < 0.01f && std::fabs(made.gain.y - 0.503f) < 0.01f && made.gain.z == 0.0f, "of its own colour");
    expect(std::fabs(made.emission.x - 50.0f) < 1.0f, "with a glint of its own, a lit body's half of white: its facets still show");
    s.gain = {0.503f, 0.503f, 0.503f};  // a silver Star Bit, over the orange of its file
    std::uint32_t silver = 0x140B33BEu, silver_index = 55u << 12u | 153u, silver_optics = 255u;
    pbr::SurfaceRecord grey = pbr::pack_surface(s);
    rt_gem(true, silver, silver_index, silver_optics, grey);
    expect(silver == 0x14FFFFFFu, "a silver one is clear, not its file's orange");
    s.gain = {1.0f, 0.0f, 1.0f};  // a door's jewel: its colour in a map and its vertices
    s.vertex_on_map = true;
    s.texture[0] = s.texture[3] = 0x4cdu;
    pbr::SurfaceRecord jewel = pbr::pack_surface(s);
    rt_gem(true, colour, index, optics, jewel);
    const pbr::SurfaceNumbers worn = pbr::unpack_surface(jewel);
    expect(worn.transport == pbr::Transport::Opaque && worn.vertex_on_map && worn.texture[0] == 0x4cdu && worn.texture[3] == 0x4cdu,
           "with its art kept, and its light times it");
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

// The Observatory's pipes (rt_mends.h), of a pak of any age: metal, with a light of its own that follows the game's colours; any other
// material is left as it is.
void the_observatory_pipes() {
    const auto halves = [](int low, int high) {
        return static_cast<std::uint32_t>(static_cast<std::uint16_t>(low)) | static_cast<std::uint32_t>(static_cast<std::uint16_t>(high)) << 16u;
    };
    const auto put = [](std::uint8_t* record, std::uint32_t at, float v) { std::memcpy(record + at, &v, sizeof(v)); };
    // The kitchen's (astrostarplatekitchen silver_v(3)): 2 lerp(C0, C1, the vertices' grey), as the pak has it.
    const int c0[3] = {97, 11, 2}, c1[3] = {254, 87, 87};
    std::vector<std::uint32_t> program(kRtProgramHeadWords + kRtProgramStageWords, 0u);
    program[kRtProgramValuesWord] = halves(c0[0], c0[1]);
    program[kRtProgramValuesWord + 1u] = halves(c0[2], 0);
    program[kRtProgramValuesWord + 2u] = halves(c1[0], c1[1]);
    program[kRtProgramValuesWord + 3u] = halves(c1[2], 0);
    std::uint8_t old[kRtmtBytes]{};
    old[0] = 1u;  // gloss
    old[1] = 1u;  // one stage
    put(old, 4u, 0.14f);
    put(old, 8u, 1.0f);
    put(old, kRtmtShineAt, -1.0f);
    expect(rt_is_pipe("silver_v(3)", old), "the old row is known");
    expect(!rt_is_pipe("silver_v(2)", old) && !rt_is_pipe("silver_v", old), "the plate's brackets and rim are not pipes");
    std::uint8_t mended[kRtmtBytes];
    std::memcpy(mended, old, sizeof(old));
    rt_pipe_mend(mended, program.data() + kRtProgramValuesWord);
    std::uint8_t again[kRtmtBytes];
    std::memcpy(again, mended, sizeof(mended));
    rt_pipe_mend(again, program.data() + kRtProgramValuesWord);
    expect(rt_is_pipe("silver_v(3)", mended) && std::memcmp(again, mended, sizeof(again)) == 0, "the row cooked now, with its light, is a pipe as it stands");
    std::uint8_t lit[kRtmtBytes];
    std::memcpy(lit, old, sizeof(old));
    put(lit, kRtmtGlowAt + 12u, 5.0f);
    expect(!rt_is_pipe("silver_v(3)", lit), "a pack's own light is left alone");

    RtLook look;
    rt_look_of_record(mended, look);
    expect((look.index & kRtLookShowsItself) == 0u, "it is lit as a surface: metal, not a picture of its colour");
    expect(look.glow[3] == kRtPipeCandela && look.glow[0] == 1.0f && std::fabs(look.glow[1] - 87.0f / 254.0f) < 0.001f, "its lamp has its bright colour");
    look.glow_cooked_known = rt_row_colour(program.data() + kRtProgramValuesWord, look.glow_source & 31u, look.glow_cooked);
    float colour[3];
    const float open[3] = {254.0f / 255.0f, 87.0f / 255.0f, 87.0f / 255.0f}, shut[3] = {30.0f / 255.0f, 12.0f / 255.0f, 12.0f / 255.0f}, black[3] = {};
    expect(look.glow_cooked_known && std::fabs(rt_live_glow(look, open, colour) - kRtPipeCandela) < 0.1f, "an open dome's pipe lights whole");
    expect(rt_live_glow(look, shut, colour) < 0.15f * kRtPipeCandela, "a shut dome's hardly");
    expect(rt_live_glow(look, black, colour) == 0.0f, "a black one not at all");

    // Its surface: from the silver cooked for it, at the cooked colours and at the draw's own.
    pbr::SurfaceNumbers silver;
    silver.metalness = 1.0f;
    silver.f0 = {0.97f, 0.96f, 0.92f};
    silver.roughness = 0.12f;
    const pbr::SurfaceRecord cooked = pbr::pack_surface(silver);
    const auto shown = [](const pbr::SurfaceRecord& record, float grey) {
        const pbr::SurfaceNumbers n = pbr::unpack_surface(record);
        return std::array<float, 3>{n.gain.x * grey + n.base.x, n.gain.y * grey + n.base.y, n.gain.z * grey + n.base.z};
    };
    const auto near_to = [](const std::array<float, 3>& v, float x, float y, float z) {
        return std::fabs(v[0] - x) < 0.01f && std::fabs(v[1] - y) < 0.01f && std::fabs(v[2] - z) < 0.01f;
    };
    const pbr::SurfaceRecord neon = rt_pipe_record(cooked, program.data(), program.size(), nullptr);
    const pbr::SurfaceNumbers n = pbr::unpack_surface(neon);
    const float bare_steel = (1.0f - 194.0f / 255.0f) * kRtPipeSteel;
    expect(near_to(shown(neon, 0.0f), 194.0f / 255.0f + bare_steel, 22.0f / 255.0f + bare_steel, 4.0f / 255.0f + bare_steel), "its dark end is twice C0 over steel");
    expect(near_to(shown(neon, 1.0f), 1.0f, 174.0f / 255.0f, 174.0f / 255.0f), "its bright end twice C1, white at most");
    expect(n.metalness == 1.0f && n.f0_from_art && n.vertex_on_map && std::fabs(n.emission.x - kRtPipeLight) < 1.0f && n.texture[3] == n.texture[0],
           "a tube of metal in its colour, whose light takes it too");
    expect(n.emission.x < 0.99f * 100.0f, "its light lies over its lit face and never stands for it");
    std::array<std::uint32_t, 15> live{};
    live[0] = 3u;  // C0 and C1 are the draw's
    live[1] = halves(5, 5);
    live[2] = halves(5, 0);
    live[3] = halves(30, 12);
    live[4] = halves(12, 0);
    const pbr::SurfaceRecord dark = rt_pipe_record(cooked, program.data(), program.size(), live.data());
    const float shut_steel = (1.0f - 60.0f / 255.0f) * kRtPipeSteel;
    expect(near_to(shown(dark, 1.0f), 60.0f / 255.0f + shut_steel, 24.0f / 255.0f + shut_steel, 24.0f / 255.0f + shut_steel) &&
               pbr::unpack_surface(dark).emission.x < 2.0f && pbr::unpack_surface(dark).metalness == 1.0f,
           "a shut dome's pipe is bare steel and gives no light");
    const pbr::SurfaceRecord bare = rt_pipe_record(cooked, nullptr, 0u, nullptr);
    expect(std::equal(std::begin(bare.words), std::end(bare.words), std::begin(cooked.words)), "with no program its cooked surface");
}

// The 12 stages whose table turns the sky model 30 degrees about its x, where the game draws it upright (by its bearing
// alone): the drawn sky, brought to the table (rt_sky_tilt), shows its sun within a degree of where the stage's light
// comes from. `golden` lies in runtime/src/render/pbr; the table in crates/nebula-import/data.
void the_sky_tilt(const std::string& golden) {
    const std::string at = golden.substr(0, golden.find("runtime")) + "crates/nebula-import/data/celestial.tsv";
    std::ifstream table(at);
    expect(static_cast<bool>(table), "the celestial table opens");
    using Turn = std::array<float, 9>;
    const auto turned = [](const float* rows, const std::array<float, 3>& v) {
        return std::array<float, 3>{rows[0] * v[0] + rows[1] * v[1] + rows[2] * v[2], rows[3] * v[0] + rows[4] * v[1] + rows[5] * v[2],
                                    rows[6] * v[0] + rows[7] * v[1] + rows[8] * v[2]};
    };
    const auto degrees = [](const std::array<float, 3>& a, const std::array<float, 3>& b) {
        const float along = (a[0] * b[0] + a[1] * b[1] + a[2] * b[2]) /
                            std::sqrt((a[0] * a[0] + a[1] * a[1] + a[2] * a[2]) * (b[0] * b[0] + b[1] * b[1] + b[2] * b[2]));
        return std::acos(std::clamp(along, -1.0f, 1.0f)) * 57.29578f;
    };
    // vrorbit's painted sun in its model: on the horizon, straight behind.
    const std::array<float, 3> painted{0.0024f, -0.0117f, -1.0f};
    const float radian = 0.017453293f;
    int stages = 0, suns = 0;
    float bearing = 0.0f;
    std::string stage, line;
    bool of_twelve = false;
    while (std::getline(table, line)) {
        std::vector<std::string> cells;
        std::istringstream in(line);
        for (std::string cell; std::getline(in, cell, '\t');) {
            cells.push_back(cell);
        }
        cells.resize(std::max<std::size_t>(cells.size(), 7u));
        const float cx = std::cos(30.0f * radian), sx = std::sin(30.0f * radian);
        const float cy = std::cos(bearing * radian), sy = std::sin(bearing * radian);
        if (cells[1] == "stage" || cells[1] == "interior") {
            float turn[3] = {0.0f, 0.0f, 0.0f};
            std::istringstream(cells[6]) >> turn[0] >> turn[1] >> turn[2];
            stage = cells[0];
            bearing = turn[1];
            of_twelve = turn[0] == 30.0f && turn[2] == 0.0f && (cells[5].rfind("vrorbit", 0) == 0 || cells[5].rfind("vrdarkspace", 0) == 0) &&
                        stage != "CubeBubbleExLv2Galaxy";  // the game turns this one so itself
            if (!of_twelve) {
                continue;
            }
            ++stages;
            const float c = std::cos(bearing * radian), s = std::sin(bearing * radian);
            const Turn game{c, 0.0f, s, 0.0f, 1.0f, 0.0f, -s, 0.0f, c};
            const Turn whole{c, sx * s, cx * s, 0.0f, cx, -sx, -s, sx * c, cx * c};  // celestial.rs turn_rows: Ry Rx
            const float drawn_up[3] = {0.0f, 1.0f, 0.0f}, table_up[3] = {whole[1], whole[4], whole[7]};
            float tilt[9];
            rt_sky_tilt(drawn_up, table_up, tilt);
            for (const std::array<float, 3>& way : {painted, std::array<float, 3>{1.0f, 0.0f, 0.0f}, std::array<float, 3>{0.3f, 0.8f, 0.5f}}) {
                const std::array<float, 3> shown = turned(tilt, turned(game.data(), way));
                expect(degrees(shown, turned(whole.data(), way)) < 1.0f, ("the drawn sky stands as the table holds it: " + stage).c_str());
            }
        } else if (of_twelve && cells[1] == "sun" && cells[2] != "mesh" && cells[2] != "sky") {
            std::array<float, 3> light{};
            std::istringstream(cells[2]) >> light[0] >> light[1] >> light[2];
            const Turn game{cy, 0.0f, sy, 0.0f, 1.0f, 0.0f, -sy, 0.0f, cy};
            const float drawn_up[3] = {0.0f, 1.0f, 0.0f}, table_up[3] = {sx * sy, cx, sx * cy};
            float tilt[9];
            rt_sky_tilt(drawn_up, table_up, tilt);
            ++suns;
            expect(degrees(turned(tilt, turned(game.data(), painted)), light) < 1.0f,
                   ("the drawn sun stands within a degree of the light's: " + stage).c_str());
        }
    }
    // Gateway's sun stood under the ground the player starts on; its row is a light on the drawn sun's bearing now (sky-sun).
    expect(stages == 12 && suns == 9, "the table's twelve such stages, nine with a sun in numbers");
    // The game turns it so itself, or holds it upright as the table does: nothing is added.
    const float tabled[3] = {0.3536f, 0.8660f, 0.3536f}, upright[3] = {0.0f, 1.0f, 0.0f}, side[3] = {1.0f, 0.0f, 0.0f};
    for (const auto& [drawn, held] : {std::pair{tabled, tabled}, std::pair{upright, upright}, std::pair{side, upright}}) {
        float tilt[9];
        rt_sky_tilt(drawn, held, tilt);
        expect(tilt[0] == 1.0f && tilt[4] == 1.0f && tilt[8] == 1.0f && tilt[1] == 0.0f && tilt[3] == 0.0f,
               "a sky drawn as the table holds it, or held another way altogether, is left alone");
    }
}

// Haze is our air alone, as thin as the real world's (rt_stages.tsv `air`, per unit): 0 in space and rooms, 5e-7 a clear
// day, 1.5e-6 over a sea, a desert or lava. Thirty to a hundred times that greyed whatever stood far off (Dusty Dune's
// cacti and platforms one flat grey-brown).
// A lamp's light takes the hue of its bright core: a white flame with a blue rim lights white, not blue.
void a_lamp_takes_its_cores_hue() {
    const double prm[3] = {0.95, 0.97, 1.0}, env[3] = {0.0, 0.1, 1.0};
    for (unsigned mode : {2u, 4u}) {
        const double red = rt_lamp_hue(mode, prm[0], env[0], 0.5, 0.5), blue = rt_lamp_hue(mode, prm[2], env[2], 0.5, 0.5);
        expect(red > 0.9 * blue, "the core's hue, not the rim's");
    }
    expect(rt_particle_seen(4u, prm[0], env[0], 0.5) < 0.6 * rt_particle_seen(4u, prm[2], env[2], 0.5), "the mean is the rim's blue");
    double cool[3] = {0.2, 0.35, 1.0}, warm[3] = {1.0, 0.45, 0.1};
    rt_pale_cool_flame(cool);
    rt_pale_cool_flame(warm);
    expect(cool[0] >= 0.75 && cool[1] >= 0.75 && cool[2] == 1.0, "a ghost candle's light is a pale blue-white");
    expect(warm[1] == 0.45 && warm[2] == 0.1, "a warm fire keeps its orange");
}

void the_air_is_thin(const std::string& golden) {
    std::ifstream table(golden.substr(0, golden.find("runtime")) + "crates/nebula-import/data/rt_stages.tsv");
    expect(static_cast<bool>(table), "the stages' table opens");
    std::string line, thick;
    int rows = 0;
    while (std::getline(table, line)) {
        std::vector<std::string> cells;
        std::istringstream in(line);
        for (std::string cell; std::getline(in, cell, '\t');) {
            cells.push_back(cell);
        }
        if (cells.size() < 8u || cells[0][0] == '#' || cells[0] == "stage") {
            continue;
        }
        ++rows;
        if (std::strtof(cells[6].c_str(), nullptr) > 1.5e-6f * 1.001f) {
            thick += cells[0] + " ";
        }
    }
    expect(rows >= 45 && thick.empty(), "no stage's air is thicker than the thickest of the real world's: " + thick);
}

// A stage is lit by its own sky and sun, never by a number raised by hand to make up for a missing floor: only the Star
// Festival's night and the library's fireside, the owner's own orders, give their sun or sky another strength.
void no_hand_floor(const std::string& golden) {
    std::ifstream table(golden.substr(0, golden.find("runtime")) + "crates/nebula-import/data/rt_stages.tsv");
    expect(static_cast<bool>(table), "the stages' table opens");
    std::string line, lifted;
    while (std::getline(table, line)) {
        std::vector<std::string> cells;
        std::istringstream in(line);
        for (std::string cell; std::getline(in, cell, '\t');) {
            cells.push_back(cell);
        }
        if (cells.size() < 8u || cells[0][0] == '#' || cells[0] == "stage" || cells[0] == "PeachCastleGardenGalaxy" || cells[0] == "LibraryRoom") {
            continue;
        }
        for (const int column : {2, 4, 5}) {
            if (!cells[column].empty() && std::strtof(cells[column].c_str(), nullptr) != 1.0f) {
                lifted += cells[0] + " ";
            }
        }
    }
    expect(lifted.empty(), "no stage's light is raised or dimmed by hand: " + lifted);
}

// The Star Festival's night is what its row says: no list in the program lays another sun or sky over the table's (one
// did, five times weaker than the row read).
void the_star_festivals_night(const std::string& golden) {
    std::ifstream table(golden.substr(0, golden.find("runtime")) + "crates/nebula-import/data/rt_stages.tsv");
    const std::string text{std::istreambuf_iterator<char>(table), std::istreambuf_iterator<char>()};
    RtStageTable rows;
    rows.read(text);
    const RtStage* night = rows.find(rt_stage_hash("PeachCastleGardenGalaxy"));
    expect(night != nullptr && night->sun_gain == 0.42f && night->sky_gain == 0.55f && night->ambient_gain == 1.0f,
           "the castle garden's night is its row's numbers");
}

// The library is a warm fireside: a small share of the even light the game lays in the room beside its traced lamps and fire, and no other room's
// is touched (rt_stage_light).
void the_librarys_fireside(const std::string& golden) {
    std::ifstream table(golden.substr(0, golden.find("runtime")) + "crates/nebula-import/data/rt_stages.tsv");
    const std::string text{std::istreambuf_iterator<char>(table), std::istreambuf_iterator<char>()};
    RtStageTable rows;
    rows.read(text);
    const RtStage* library = rows.find(rt_stage_hash("LibraryRoom"));
    expect(library != nullptr && library->sky_gain == 0.08f && library->ambient_gain == 1.0f && library->sun_gain == 1.0f, "the library's fireside is its row's number");
    for (const char* other : {"FactoryGalaxy", "DarkRoomGalaxy"}) {
        const RtStage* room = rows.find(rt_stage_hash(other));
        expect(room != nullptr && room->sky_gain == 1.0f && room->ambient_gain == 1.0f, "the other rooms keep all of the game's light");
    }
}

// A light change (a `phase` row) is read by nothing until the game asks for it (celestial_set_phase has no caller), so
// the table holds none: what it says of a stage is what the player sees.
void no_unasked_light_change(const std::string& golden) {
    std::ifstream table(golden.substr(0, golden.find("runtime")) + "crates/nebula-import/data/celestial.tsv");
    expect(static_cast<bool>(table), "the celestial table opens");
    std::string line, unread;
    while (std::getline(table, line)) {
        const std::size_t tab = line.find('\t');
        if (!line.empty() && line[0] != '#' && tab != std::string::npos && line.compare(tab + 1u, 6u, "phase\t") == 0) {
            unread += line.substr(0u, tab) + " ";
        }
    }
    expect(unread.empty(), "no light change stands in the table that the game never asks for: " + unread);
}

// A crystal cage as the game's file holds it (crystalcagem: 164 triangles a hull, its glass inside out, its sheen a hundredth smaller).
void the_near_hull() {
    const RtHull walls{{-223.0f, 0.0f, -228.0f}, {223.0f, 865.0f, 229.0f}, 492u, 2.4e7}, sheen{{-219.0f, 5.0f, -225.0f}, {220.0f, 849.0f, 225.0f}, 492u, -2.3e7};
    expect(rt_near_hull(walls, sheen), "the sheen on a cage's near walls holds the stone's near walls");
    expect(!rt_near_hull(sheen, walls), "and never the other way round: a stone's near walls stay");
    RtHull other = sheen;
    other.volume = 2.3e7;
    expect(!rt_near_hull(walls, other), "one wound as the glass is lies on the same far walls");
    other = sheen;
    other.corners = 210u;
    expect(!rt_near_hull(walls, other), "the sheen of the small stone beside it is another's");
    other = sheen;
    other.max[1] = 420.0f;
    expect(!rt_near_hull(walls, other), "a layer over a part of the crystal is no hull of it");
    other = sheen;
    other.volume = 0.0;
    expect(!rt_near_hull(walls, other), "a flat sheet has no near side");
    // Gateway's bell, its sheen and its inner wall (heavensdoorinsidecage).
    const RtHull bell{{-274.0f, 0.0f, -274.0f}, {275.0f, 700.0f, 275.0f}, 3360u, 4.6e7};
    RtHull inner{{-256.0f, 6.0f, -256.0f}, {256.0f, 646.0f, 256.0f}, 816u, 3.4e7};
    expect(rt_inner_wall(bell, inner), "a hull a little inside the glass is a bell's inner wall");
    expect(!rt_inner_wall(walls, sheen), "a sheen is none");
    inner.volume = -3.4e7;
    expect(!rt_inner_wall(bell, inner), "nor is one wound the other way round");
    const RtHull core{{-223.0f, 0.0f, -250.0f}, {223.0f, 445.0f, 249.0f}, 528u, 2.4e7}, flower{{-747.0f, -200.0f, -750.0f}, {748.0f, 1243.0f, 750.0f}, 798u, 4.9e8};
    expect(!rt_inner_wall(flower, core), "nor the small crystal in the middle of a large one");
}

int main(int count, char** arguments) {
    if (count < 2) {
        std::cerr << "usage: galaxy_rt_records_tests <runtime/src/render/pbr/pbr_pak_golden.txt>\n";
        return 2;
    }
    the_pak(section_of(arguments[1]));
    the_stage_light();
    the_day_sun();
    if (count > 2) {
        print_day_table(arguments[2]);
    }
    the_sky_glow();
    the_room_key();
    white_stays_white();
    the_second_body();
    the_sky_tilt(arguments[1]);
    the_air_is_thin(arguments[1]);
    no_hand_floor(arguments[1]);
    the_star_festivals_night(arguments[1]);
    the_librarys_fireside(arguments[1]);
    no_unasked_light_change(arguments[1]);
    the_near_hull();
    the_live_colour();
    the_two_colour_blend();
    a_colour_added_to_a_picture();
    a_half_taken_off_for_the_reflections();
    a_register_added_under_the_corners();
    a_hull_cut_at_grey_corners();
    a_body_under_soot();
    a_ramp_between_two_colours();
    a_hue_the_record_lacks();
    a_plain_colour_under_grey_maps();
    a_glow_of_two_colours();
    the_look_of_a_record();
    a_clear_gem_is_clear_with_a_tint();
    glass_takes_its_records_hue();
    a_gem_drawn_solid_is_dyed_through();
    the_observatory_pipes();
    a_lamp_takes_its_cores_hue();
    the_list();
    if (g_failed == 0) {
        std::cout << "PASS\n";
    }
    return g_failed == 0 ? 0 : 1;
}
