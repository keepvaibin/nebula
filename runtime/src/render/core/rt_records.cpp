// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "render/core/rt_records.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "galaxy/render/rt/rt_stage.h"
#include "render/core/rt_emitters.h"
#include "render/core/rt_program_tint.h"
#include "render/core/rt_stages.h"

namespace galaxy::render::core {

void rt_room_key(RtStageRecord& record, std::span<const pbr::CelestialPortal> portals) noexcept {
    record.room = record.key.body == pbr::kNoSun;
    if (!record.room) {
        return;
    }
    float most = 0.0f, all = 0.0f;
    for (const pbr::CelestialPortal& p : portals) {
        const float light = 0.2126f * p.illuminance.x + 0.7152f * p.illuminance.y + 0.0722f * p.illuminance.z;
        all += std::isfinite(light) ? std::max(light, 0.0f) : 0.0f;
        if (p.toward.y >= kRtPortalFromAbove && light > most) {
            most = light;
            record.key = {p.toward, p.angular_radius, p.illuminance, 0u, pbr::CelestialKind::AuthoredSkySun, false};
        }
    }
    // The windows the key is not (level ones, a second from above): their light spread over the room, which a face takes
    // in the mean over every way it may turn (lux / 4 pi as a luminance), where the row's lighting is not more.
    record.lighting = std::max(record.lighting, (all - most) / (4.0f * 3.14159265f));
}

void rt_second_body(RtStageRecord& record, std::span<const pbr::CelestialBody> bodies) noexcept {
    record.fill_light = {0.0f, 0.0f, 0.0f};
    if (record.key.body == pbr::kNoSun || record.key.both_ways) {
        return;
    }
    float most = 0.0f;
    for (std::uint32_t k = 0; k < bodies.size(); ++k) {
        const pbr::CelestialBody& b = bodies[k];
        const float light = 0.2126f * b.illuminance.x + 0.7152f * b.illuminance.y + 0.0722f * b.illuminance.z;
        const bool wide = b.kind == pbr::CelestialKind::PlanetShine || b.kind == pbr::CelestialKind::LavaSun || b.kind == pbr::CelestialKind::GalaxyCore;
        if (k != record.key.body && wide && std::isfinite(light) && light > most) {
            most = light;
            record.fill_toward = b.toward;
            record.fill_radius = b.angular_radius;
            record.fill_light = b.illuminance;
        }
    }
}

bool RtSurfaces::open(std::string_view bytes, std::string& why) {
    pak_.reset();
    stages_.clear();
    bytes_.clear();
    if (bytes.empty()) {
        why = "the pak has none";
        return false;
    }
    bytes_.resize((bytes.size() + sizeof(pbr::SurfaceRecord) - 1u) / sizeof(pbr::SurfaceRecord));
    std::memcpy(bytes_.data(), bytes.data(), bytes.size());
    std::optional<pbr::PbrPak> pak = pbr::PbrPak::open(std::as_bytes(std::span(bytes_)).first(bytes.size()), why);
    if (!pak) {
        return false;
    }
    std::unordered_map<std::uint32_t, RtStageRecord> stages;
    for (const pbr::PakStage& stage : pak->stages()) {
        const std::string_view name(stage.name, std::find(std::begin(stage.name), std::end(stage.name), '\0') - std::begin(stage.name));
        const std::optional<pbr::StageLight> light = pbr::StageLight::resolve(stage.celestial, stage.sky, why);
        if (!light) {
            why = std::string(name) + ": " + why;
            return false;
        }
        RtStageRecord record{light->key(), {}, stage.celestial.exposure_low, stage.celestial.exposure_high, stage.sky.lighting};
        rt_room_key(record, stage.celestial.portals());
        rt_second_body(record, stage.celestial.bodies());
        const pbr::float3 up = pbr::sky_to_stage(stage.celestial, {0.0f, 1.0f, 0.0f});
        record.sky_up[0] = up.x;
        record.sky_up[1] = up.y;
        record.sky_up[2] = up.z;
        if (stage.celestial.sky_radiance < pak->skies().size()) {
            const pbr::float3 fill = pak->skies()[stage.celestial.sky_radiance].fill;
            const float scale = stage.celestial.sky_scale / 100.0f;
            record.sky = {fill.x * scale, fill.y * scale, fill.z * scale};
        }
        stages.emplace(rt_stage_hash(name), record);
    }
    stages_ = std::move(stages);
    pak_ = std::move(pak);
    return true;
}

RtRecordUse RtSurfaces::use_of(std::uint64_t model, std::uint32_t material, std::span<const std::uint64_t> images) const noexcept {
    RtRecordUse use;
    const std::optional<std::uint32_t> found = pak_ && model != 0u ? pak_->record_of(model, material) : std::nullopt;
    if (!found) {
        return use;
    }
    const pbr::SurfaceRecord& record = pak_->records()[*found];
    for (int k = 0; k < 5; ++k) {
        const std::uint32_t map = k < 4 ? record.words[11 + k] & pbr::kNoTexture : record.words[15] & pbr::kNoHeight;
        if (map == (k < 4 ? pbr::kNoTexture : pbr::kNoHeight)) {
            continue;
        }
        const std::uint64_t image = map < pak_->maps().size() ? pak_->maps()[map].image : 0u;
        const auto at = image != 0u ? std::find(images.begin(), images.end(), image) : images.end();
        if (at != images.end() && at - images.begin() < RtRecordUse::kNoMap) {
            use.maps[k] = static_cast<std::uint8_t>(at - images.begin());
        } else if (k == 0 || k == 3) {
            return {};  // a surface without its colour, or a light without its shape, is another surface
        }
    }
    use.record = *found;
    return use;
}

std::optional<RtStageRecord> RtSurfaces::stage(std::uint32_t stage) const noexcept {
    const auto it = stages_.find(stage);
    return stage != 0u && it != stages_.end() ? std::optional(it->second) : std::nullopt;
}

RtWhiteHeld rt_white_held(const float sun[3], const float sky[3]) noexcept {
    const auto luminance = [](const float* c) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; };
    const auto ratio = [](const float (&c)[3]) {
        return std::max({c[0], c[1], c[2]}) / std::max(std::min({c[0], c[1], c[2]}), 1e-6f);
    };
    const float sky_lum = luminance(sky), sun_lum = luminance(sun);
    if (!std::isfinite(sky_lum) || !std::isfinite(sun_lum)) {
        return {};
    }
    const bool lit = sun_lum > 1e-4f, warm = lit && sun[0] >= sun[2];
    const float own[3] = {sun[0], sun[1], sun[2]};
    const float most = warm && ratio(own) <= kRtShadeTint ? kRtWhiteTint : kRtShadeTint;
    // The most of each colour kept that holds every bound; both grey holds them all.
    for (int of_sun = 50; of_sun >= 0; --of_sun) {
        const float keep_sun = static_cast<float>(of_sun) * 0.02f;
        float lamp[3];
        for (int c = 0; c < 3; ++c) {
            lamp[c] = std::max(sun_lum + keep_sun * (sun[c] - sun_lum), 0.0f);
        }
        if (lit && ratio(lamp) > kRtShadeTint) {
            continue;
        }
        for (int of_sky = 100; of_sky >= 0; --of_sky) {
            const float keep_sky = static_cast<float>(of_sky) * 0.01f;
            float shade[3], floor[3];
            for (int c = 0; c < 3; ++c) {
                shade[c] = std::max(sky_lum + keep_sky * (sky[c] - sky_lum), 0.0f);
                floor[c] = kRtFullSun * lamp[c] + shade[c];
            }
            if (sky_lum > 1e-5f && ratio(shade) > kRtShadeTint) {
                continue;
            }
            // One part in a hundred past red is neutral.
            if (!lit || (ratio(floor) <= most && (!warm || std::max(floor[1], floor[2]) <= floor[0] * 1.01f))) {
                return {lit ? 1.0f - keep_sun : 0.0f, sky_lum > 1e-5f ? 1.0f - keep_sky : 0.0f};
            }
        }
    }
    return {1.0f, 1.0f};
}

void rt_sky_tilt(const float drawn_up[3], const float table_up[3], float (&rows)[9]) noexcept {
    for (int k = 0; k < 9; ++k) {
        rows[k] = k % 4 == 0 ? 1.0f : 0.0f;
    }
    const float a_length = std::sqrt(drawn_up[0] * drawn_up[0] + drawn_up[1] * drawn_up[1] + drawn_up[2] * drawn_up[2]);
    const float b_length = std::sqrt(table_up[0] * table_up[0] + table_up[1] * table_up[1] + table_up[2] * table_up[2]);
    if (!(a_length > 1e-4f && b_length > 1e-4f)) {
        return;
    }
    float a[3], b[3];
    for (int c = 0; c < 3; ++c) {
        a[c] = drawn_up[c] / a_length;
        b[c] = table_up[c] / b_length;
    }
    const float along = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    if (!(along < 0.999848f && along > 0.7071f)) {  // cos 1 degree, cos 45
        return;
    }
    const float v[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    const float share = 1.0f / (1.0f + along);
    const float cross[9] = {0.0f, -v[2], v[1], v[2], 0.0f, -v[0], -v[1], v[0], 0.0f};
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            float square = 0.0f;
            for (int k = 0; k < 3; ++k) {
                square += cross[r * 3 + k] * cross[k * 3 + c];
            }
            rows[r * 3 + c] += cross[r * 3 + c] + square * share;
        }
    }
}

RtStageLight rt_stage_light(const RtStageRecord* record, const RtStage& row, const float* dome, const float* place) noexcept {
    constexpr float kLuma[3] = {0.2126f, 0.7152f, 0.0722f};
    // The least light of the lighting sky: open space's starlight, so a silhouette under a black sky is never quite black.
    constexpr float kStarlight = 0.004f;
    // How much of a painted sky's saturation its glow keeps and its bluest channel against its reddest, at most: a painted
    // sky's pure blue over every shade turned sand mint and stone violet.
    constexpr float kHue = 0.55f, kRatio = 2.2f;
    float sun[3] = {1.0f, 1.0f, 1.0f}, level = 1.0f;
    const bool lit = record == nullptr || record->key.body != pbr::kNoSun;
    // White is the least the eye settles to where no sun lights the stage (a room).
    float white = record != nullptr ? std::max(record->white_low, 1.0f) : kRtWhiteDefault;
    if (record != nullptr && lit) {
        const pbr::float3 light = record->key.illuminance;
        const float lux = kLuma[0] * light.x + kLuma[1] * light.y + kLuma[2] * light.z;
        if (lux > 1e-3f && std::isfinite(lux)) {
            // A disc lights in its own colour; a body that fills a part of the sky in its colour as a light's (rt_body_tint).
            if (pbr::is_sun(record->key.kind)) {
                sun[0] = light.x / lux;
                sun[1] = light.y / lux;
                sun[2] = light.z / lux;
            } else {
                rt_body_tint(light.x, light.y, light.z, sun);
            }
            const float shown = lux / 3.14159265f / (1.0f - kRtSkyShare);  // cd/m2, a white face under both
            white = std::clamp(shown, std::max(record->white_low, 1.0f), std::max(record->white_high, 1.0f));
            level = shown / white;
        }
    }
    // The drawn sky: as measured, else its record's mean of it, else (a mod's stage) the sky's even share.
    float drawn[3] = {kRtSkyShare, kRtSkyShare, kRtSkyShare};
    for (int c = 0; c < 3; ++c) {
        const float shows = dome != nullptr ? dome[c] : record != nullptr ? (c == 0 ? record->sky.x : c == 1 ? record->sky.y : record->sky.z) : drawn[c];
        drawn[c] = std::isfinite(shows) ? std::max(shows, 0.0f) : 0.0f;
    }
    const float gives = kLuma[0] * drawn[0] + kLuma[1] * drawn[1] + kLuma[2] * drawn[2];
    float least = record != nullptr ? std::max(record->lighting, 0.0f) / white : kRtSkyShare;
    // An open stage that says how much its shade has is taken at its word (a night, a ship over a dark planet): neither the open sky's
    // share, nor the light the game lays about the player, nor a low sun's lifts it. At 0.42 of white the Observatory's shade was flat
    // and Mario stood in its dark parts as bright as by day.
    const bool told = record != nullptr && !record->room && record->lighting > 0.0f;
    if (!lit && !(least > 0.0f)) {
        least = kRtRoomShare;
    }
    if (record != nullptr && lit) {
        const float laid = place != nullptr ? kLuma[0] * place[0] + kLuma[1] * place[1] + kLuma[2] * place[2] : 0.0f;
        const float here = std::clamp(std::isfinite(laid) ? laid : 0.0f, 0.0f, kRtPlaceMost);
        if (record->room) {
            least = std::max(least, here);  // what the light from above does not reach is as light as the game keeps it
        } else if (!told) {
            const float dark = std::clamp(1.0f - gives / kRtOpenShare, 0.0f, 1.0f);  // a sky that lights by itself: as it is drawn
            least = std::max(least, kRtOpenShare + (std::max(here, kRtOpenShare) - kRtOpenShare) * dark);
            if (record->key.kind == pbr::CelestialKind::Sun || record->key.kind == pbr::CelestialKind::AuthoredSkySun) {
                const float ground = (1.0f - kRtSkyShare) * level * std::max(record->key.toward.y, 0.0f);
                least = std::max(least, std::min(kRtLevelShare - ground, kRtPlaceMost));
            }
        }
    }
    least = std::max(least, kStarlight);
    float hue[3] = {1.0f, 1.0f, 1.0f};
    if (gives > 1e-5f) {
        rt_sky_hue(drawn, kHue, kRatio, hue);
        const float share = std::clamp(gives / least, 0.0f, 1.0f) * std::clamp(row.sky_hue, 0.0f, 1.0f);
        for (float& c : hue) {
            c = 1.0f + (c - 1.0f) * share;
        }
    }
    // The row's gains on the lighting sky: the ambient gain on the display's encoding of the sky's share, as the art names
    // an ambient (a doubling there is more than fourfold the light).
    const float encoded = (1.055f * std::pow(kRtSkyShare, 1.0f / 2.4f) - 0.055f) * std::max(row.ambient_gain, 0.0f);
    const float gained = encoded <= 0.04045f ? encoded / 12.92f : std::pow((encoded + 0.055f) / 1.055f, 2.4f);
    const float gain = gained / kRtSkyShare * std::max(row.sky_gain, 0.0f);
    // A room's light comes by its portals and its even share alone: a picture outside it (Matter Splatter's green void)
    // lights nothing by itself, or it outweighs the light from above and dyes the floor.
    const bool room = record != nullptr && record->room;
    const float add = std::max(least - (room ? 0.0f : gives), 0.0f);
    RtStageLight out{};
    out.white = white;
    // All of a room's even light goes by its row's gains, what the game lays there too. The library, lit by that and by its traced lamps and
    // fire, was three times as bright as with ray tracing off: its wood floor pale, Mario's shadow on it hard to see. Gains of 1 leave it as it
    // is to the last bit.
    const float laid_part = room && (row.ambient_gain != 1.0f || row.sky_gain != 1.0f) ? gain : 1.0f;
    for (int c = 0; c < 3; ++c) {
        out.air[c] = place != nullptr ? place[c] * laid_part : 0.0f;
    }
    out.drawn = room ? 0.0f : gain;
    for (int c = 0; c < 3; ++c) {
        out.sun[c] = lit ? sun[c] * (1.0f - kRtSkyShare) * level * std::max(row.sun_gain, 0.0f) : 0.0f;
        out.glow[c] = add * hue[c] * gain;
        out.sky[c] = drawn[c] * out.drawn + out.glow[c];
    }
    // By day what lies in the shade has the light of the sky it is seen under, as brightly as that is drawn, and never more
    // than the sun lays on level ground (kRtSunToSky), so shadows read. A yellow sun with a cyan sky made cream sand mint:
    // where a sun (never a moon or a lava sun) stands over a sky that is drawn lit (never the black of space, whose shade
    // keeps its least to stay readable), the shade is never green or warm. Mirrors and the eye keep the picture as drawn.
    if (record != nullptr && lit && !record->room &&
        (record->key.kind == pbr::CelestialKind::Sun || record->key.kind == pbr::CelestialKind::AuthoredSkySun)) {
        const auto ramp = [](float from, float to, float x) {
            const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
        };
        const float face = kLuma[0] * out.sun[0] + kLuma[1] * out.sun[1] + kLuma[2] * out.sun[2];
        const float takes = kLuma[0] * out.sky[0] + kLuma[1] * out.sky[1] + kLuma[2] * out.sky[2];
        // Never under the open stage's own floor: a shaded hedge yard stays readable by day as by night.
        const float least_day = told ? record->lighting / white : kRtOpenShare;
        const float most = std::max(kRtFullSun * face / kRtSunToSky, least_day);
        const float day = ramp(0.65f, 0.85f, face) * ramp(0.04f, 0.065f, gives);  // above the clouds is 0.066, space 0.04
        // A day's sun is warm or neutral: a snow stage's bluish one comes to neutral, its blue left to the shade.
        if (out.sun[2] > out.sun[0]) {
            for (float& c : out.sun) {
                c += (face - c) * day;
            }
        }
        if (day > 0.0f && takes > least_day) {
            out.day = true;
            out.taken = std::max(1.0f - most / takes, 0.0f) * day;
            const float blue = out.sky[2] + (std::max({out.sky[0], out.sky[1], out.sky[2]}) - out.sky[2]) * day;
            const float raised = kLuma[0] * out.sky[0] + kLuma[1] * out.sky[1] + kLuma[2] * blue;
            out.sky[2] = blue;
            for (float& c : out.sky) {
                c *= takes * (1.0f - out.taken) / raised;
            }
        }
    }
    // A painted sky's own blue, as light, made sunlit sand mint and its shade cyan (Dusty Dune): the light gives up what
    // of its colour would tint a white face past the bounds; the picture stays.
    const RtWhiteHeld held = rt_white_held(out.sun, out.sky);
    const float bright = kLuma[0] * out.sky[0] + kLuma[1] * out.sky[1] + kLuma[2] * out.sky[2];
    const float shines = kLuma[0] * out.sun[0] + kLuma[1] * out.sun[1] + kLuma[2] * out.sun[2];
    for (int c = 0; c < 3; ++c) {
        out.sky[c] += (bright - out.sky[c]) * held.sky;
        out.sun[c] += (shines - out.sun[c]) * held.sun;
    }
    out.held = held.sky;
    // The second body where it lies: its lux over pi, as a lamp's on a white face, and in the mean what it gives past the
    // sky already there, over its share of every direction.
    if (record != nullptr) {
        const float light[3] = {record->fill_light.x, record->fill_light.y, record->fill_light.z};
        out.body_rim = std::cos(std::clamp(record->fill_radius, 0.0f, 1.5707963f));
        for (int c = 0; c < 3; ++c) {
            out.body[c] = std::max(light[c], 0.0f) / (3.14159265f * white);
            out.sky[c] += std::max(out.body[c] - out.sky[c], 0.0f) * 0.5f * (1.0f - out.body_rim);
        }
    }
    return out;
}

namespace {
RtSurfaces& surfaces() {
    static RtSurfaces held;
    return held;
}
}  // namespace

const RtSurfaces& rt_surfaces() noexcept {
    return surfaces();
}

pbr::SurfaceRecord rt_record_live(const pbr::SurfaceRecord& cooked_record, const float cooked[3], const float live[3]) noexcept {
    constexpr float kStep = 1.0f / 255.0f;       // what the game's colours are told apart by
    constexpr float kDark = 8.0f * kStep;        // under it a share says nothing
    constexpr float kMostTimes = 8.0f;           // as far as a record's gain goes
    bool same = true;
    for (int c = 0; c < 3; ++c) {
        if (!std::isfinite(live[c]) || !std::isfinite(cooked[c])) {
            return cooked_record;
        }
        same = same && std::fabs(live[c] - cooked[c]) < 0.5f * kStep;
    }
    if (same) {
        return cooked_record;
    }
    pbr::SurfaceNumbers s = pbr::unpack_surface(cooked_record);
    const bool own_metal = s.metalness > 0.0f && !s.f0_from_art;
    float* const gain[3] = {&s.gain.x, &s.gain.y, &s.gain.z};
    float* const base[3] = {&s.base.x, &s.base.y, &s.base.z};
    for (int c = 0; c < 3; ++c) {
        if (cooked[c] >= kDark) {
            // The product is held to a record's range, not the share: a red Star Bit's blue, 11 of 255 as cooked, is 18
            // times that on a blue one. Map and base by one share: a steep line (a gain of 7 over a base of -6) whose gain
            // alone met the range's end sank below black at a colour hardly brighter than the file's.
            const float most = std::max({std::fabs(*gain[c]), std::fabs(*base[c]), 1e-6f});
            const float times = std::min(std::max(live[c] / cooked[c], 0.0f), std::max(kMostTimes / most, 1.0f));
            *gain[c] *= times;
            *base[c] *= times;
        } else if (!own_metal) {
            *base[c] = std::clamp(*base[c] + std::max(live[c], 0.0f) - std::max(cooked[c], 0.0f), -kMostTimes, kMostTimes);
        }
    }
    // A metal of its own colour says nothing by a dark program: where the game lights that up in a hue (a bomb about to
    // burst), the metal takes the hue; a grey leaves it as it is.
    const float lit = std::max({live[0], live[1], live[2]});
    if (own_metal && std::max({cooked[0], cooked[1], cooked[2]}) < kDark && lit >= kDark) {
        for (int c = 0; c < 3; ++c) {
            const float share = std::max(live[c], 0.0f) / lit;
            *gain[c] *= share;
            *base[c] *= share;
        }
    }
    // A light that follows the animated colour and is not already times the art's.
    if (s.pulse && cooked_record.words[14] != (cooked_record.words[11] & pbr::kSlotBits)) {
        const float was = std::max({cooked[0], cooked[1], cooked[2]}), is = std::max({live[0], live[1], live[2], 0.0f});
        if (was >= kDark) {
            s.emission = s.emission * std::min(is / was, kMostTimes);
        }
    }
    return pbr::pack_surface(s);
}

namespace {
pbr::SurfaceRecord record_in_colour(const pbr::SurfaceRecord& cooked_record, const std::uint32_t* words, std::size_t count, std::uint32_t env,
                                    const std::uint32_t* live) noexcept {
    constexpr std::uint32_t kSteps = 16u;  // the map's texels looked at, black to white
    constexpr float kAlike = 0.5f / 255.0f;
    constexpr float kDark = 8.0f / 255.0f;
    constexpr float kMostTimes = 8.0f;  // as far as a record's gain goes
    constexpr float kBlend = 40.0f / 255.0f;  // a channel this far from one share of the file's colours is a blend of its own
    std::uint32_t head[kRtProgramHeadWords];
    if (words == nullptr || count < kRtProgramHeadWords || !rt_program_head(words, live, head)) {
        return cooked_record;  // the file's own values, as most draws give them
    }
    const pbr::SurfaceNumbers cooked = pbr::unpack_surface(cooked_record);
    float was[4], is[4];  // at a mid grey of the map
    if (!rt_program_evaluate(words, count, env, 0.0f, nullptr, was)) {
        return cooked_record;
    }
    // A paint whose painted reflection leads from its dark end to its colour (a warp pipe's near black to its green) was
    // cooked at the reflection's own level, about a half, and not at the dark end (art_split.rs at_level).
    // One whose stages take a half off for what its reflections add was cooked with them at their level, about a quarter.
    float seen = 0.0f;
    if (cooked.metalness <= 0.0f && rt_program_sunk(words, count, env)) {
        seen = 0.25f;
        if (!rt_program_evaluate(words, count, env, seen, nullptr, was)) {
            return cooked_record;
        }
    } else if (cooked.metalness <= 0.0f && rt_program_ramp(words, count, env)) {
        constexpr float kRampDark = 0.5f;
        float half[4];
        if (rt_program_evaluate(words, count, env, 0.5f, nullptr, half) &&
            std::max(was[0], 0.0f) + std::max(was[1], 0.0f) + std::max(was[2], 0.0f) <
                kRampDark * (std::max(half[0], 0.0f) + std::max(half[1], 0.0f) + std::max(half[2], 0.0f))) {
            seen = 0.5f;
            std::copy(half, half + 4, was);
        }
    }
    if (!rt_program_evaluate(words, count, env, seen, live, is)) {
        return cooked_record;
    }
    // A colour the game gives to the painted highlight over a paint and to nothing else (a dome's star number, red while it is
    // new) is laid over that paint at a highlight's own level, about a quarter: the record holds the paint alone. One that is
    // the whole look (a Sling Star, gold to violet and back) is measured with it before and after.
    float seen_live = seen;
    if (seen == 0.0f && cooked.metalness <= 0.0f && cooked.transport == pbr::Transport::Opaque) {
        const auto alike = [&](float env_value, float texel) {
            float file[4], now[4];
            return !rt_program_evaluate(words, count, env, env_value, nullptr, file, texel) ||
                   !rt_program_evaluate(words, count, env, env_value, live, now, texel) ||
                   (std::fabs(now[0] - file[0]) < kAlike && std::fabs(now[1] - file[1]) < kAlike && std::fabs(now[2] - file[2]) < kAlike);
        };
        if (alike(0.0f, 0.0f) && alike(0.0f, 0.5f) && alike(0.0f, 1.0f) && !alike(0.5f, 0.5f)) {
            if (std::max({was[0], was[1], was[2]}) >= kDark) {
                seen_live = 0.25f;
            } else {
                seen = seen_live = 1.0f;
                rt_program_evaluate(words, count, env, seen, nullptr, was);
            }
            rt_program_evaluate(words, count, env, seen_live, live, is);
        }
    }
    const bool textured = (cooked.texture[0] & pbr::kNoTexture) != pbr::kNoTexture;
    // A plain paint whose stages take halves off its corners' colour (a Starshroom's hull) is cut to black at their mid grey: its
    // red said nothing of the green the game gives it, which came out half as bright and with no red. Whether it is
    // so is seen at their white, where the record holds it.
    if (!textured && cooked.metalness <= 0.0f && cooked.vertex_on_map && !cooked.vertex_on_base) {
        float file[4], now[4];
        if (rt_program_evaluate(words, count, env, seen, nullptr, file, 0.5f, 1.0f) && rt_program_evaluate(words, count, env, seen_live, live, now, 0.5f, 1.0f)) {
            const float held[3] = {cooked.gain.x + cooked.base.x, cooked.gain.y + cooked.base.y, cooked.gain.z + cooked.base.z};
            bool cut = false, other = false;
            for (int c = 0; c < 3; ++c) {
                cut = cut || (was[c] < kDark && file[c] >= kDark && held[c] >= kDark);
                other = other || std::fabs(now[c] - file[c]) >= kAlike;
            }
            if (cut && other) {
                pbr::SurfaceNumbers s = pbr::unpack_surface(rt_record_live(cooked_record, was, is));  // a light that follows the colour
                float* const gain[3] = {&s.gain.x, &s.gain.y, &s.gain.z};
                float* const base[3] = {&s.base.x, &s.base.y, &s.base.z};
                // Its hue is the one it shows where its brightest channel is nearly full (at white the others catch up and it is
                // pale), at every corner alike, and that channel is as bright as the cook held the file's.
                float hue[4]{};
                for (float corner = 0.5f; corner <= 1.0f && std::max({hue[0], hue[1], hue[2]}) < 0.9f; corner += 1.0f / 32.0f) {
                    rt_program_evaluate(words, count, env, 1.0f, live, hue, 0.25f, corner);
                }
                for (float& v : hue) {
                    v = v <= 0.04045f ? std::max(v, 0.0f) / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
                }
                const float most = std::max({hue[0], hue[1], hue[2], kDark}), bright = std::clamp(std::max({held[0], held[1], held[2]}), 0.0f, 1.0f);
                constexpr float kByCorner = 0.4f;  // of it: how far a dark corner is under a white one
                for (int c = 0; c < 3; ++c) {
                    const float colour = bright * std::max(hue[c], 0.0f) / most;
                    *gain[c] = kByCorner * colour;
                    *base[c] = (1.0f - kByCorner) * colour;
                }
                return pbr::pack_surface(s);
            }
        }
    }
    // A surface of one plain colour was cooked without what its maps add (Rainbow Mario: his red register, under two grey
    // maps). At their mid grey the program shows another colour, and a hue the game turns it to was lost in the shares: his
    // green body stayed the file's red at half. Where the record is the program with its maps black, it is measured there:
    // also where the maps only make his red brighter, which a share cannot tell, and his new green came out half as bright again.
    if (!textured && cooked.metalness <= 0.0f) {
        const float held[3] = {cooked.gain.x + cooked.base.x, cooked.gain.y + cooked.base.y, cooked.gain.z + cooked.base.z};
        const auto apart = [&held](const float (&colour)[4]) {  // the record's farthest channel from the best share of `colour`
            float along = 0.0f, whole = 0.0f, most = 0.0f;
            for (int c = 0; c < 3; ++c) {
                along += held[c] * colour[c];
                whole += colour[c] * colour[c];
            }
            const float share = whole > 1e-6f ? std::max(along / whole, 0.0f) : 0.0f;
            for (int c = 0; c < 3; ++c) {
                most = std::max(most, std::fabs(held[c] - share * colour[c]));
            }
            return most;
        };
        const auto is_held = [&held](const float (&colour)[4]) {  // the very colour, not a share of it
            constexpr float kSame = 3.0f / 255.0f;
            return std::fabs(held[0] - colour[0]) <= kSame && std::fabs(held[1] - colour[1]) <= kSame && std::fabs(held[2] - colour[2]) <= kSame;
        };
        float bare[4], bare_live[4];
        if (!is_held(was) && rt_program_evaluate(words, count, env, 0.0f, nullptr, bare, 0.0f) &&
            rt_program_evaluate(words, count, env, 0.0f, live, bare_live, 0.0f) &&
            (is_held(bare) || (apart(was) > kBlend && apart(bare) <= kBlend))) {
            return rt_record_live(cooked_record, bare, bare_live);
        }
    }
    // A record that shows next to nothing of its map is one colour as well.
    if (!textured || cooked.metalness > 0.0f || cooked.detail < 0.25f) {
        // A hue the record holds nothing of (the spin lever's red on a teal record) is one no share can give it: a channel times
        // nothing stays nothing, and the lever turned dark olive where the game turns it orange. There the record's colour is the
        // program's own at these values, from its map black to white, at the lift the cook gave the file's.
        float was_full[4], is_full[4], is_none[4];
        if (cooked.metalness <= 0.0f && rt_program_evaluate(words, count, env, seen, nullptr, was_full, 1.0f) &&
            rt_program_evaluate(words, count, env, seen_live, live, is_full, 1.0f) &&
            rt_program_evaluate(words, count, env, seen_live, live, is_none, 0.0f)) {
            const float gains[3] = {cooked.gain.x, cooked.gain.y, cooked.gain.z}, bases[3] = {cooked.base.x, cooked.base.y, cooked.base.z};
            const auto shown = [](float v) { return std::clamp(v, 0.0f, 1.0f); };
            bool lacks = false;
            float held = 0.0f, filed = 0.0f;  // the record's white and the file's, over the channels both have
            for (int c = 0; c < 3; ++c) {
                const bool none = std::fabs(gains[c]) < kDark && std::fabs(bases[c]) < kDark;
                lacks = lacks || (none && shown(is_full[c]) - shown(was_full[c]) >= kDark);
                if (!none && shown(was_full[c]) >= kDark) {
                    held += gains[c] + bases[c];
                    filed += shown(was_full[c]);
                }
            }
            if (lacks && filed >= kDark && held > 0.0f) {
                const float lift = std::clamp(held / filed, 0.25f, 4.0f);
                // A light that follows the colour is dimmed as ever; the gain and the base are the program's.
                pbr::SurfaceNumbers s = pbr::unpack_surface(rt_record_live(cooked_record, was, is));
                float* const gain[3] = {&s.gain.x, &s.gain.y, &s.gain.z};
                float* const base[3] = {&s.base.x, &s.base.y, &s.base.z};
                for (int c = 0; c < 3; ++c) {
                    *gain[c] = std::clamp(lift * (shown(is_full[c]) - shown(is_none[c])), -kMostTimes, kMostTimes);
                    *base[c] = std::clamp(lift * shown(is_none[c]), -kMostTimes, kMostTimes);
                }
                return pbr::pack_surface(s);
            }
        }
        return rt_record_live(cooked_record, was, is);
    }
    // The vertex colour on both parts or on neither is one share of the whole, which the lift below holds. On one of them the
    // program's grey for it (rt_program_evaluate) is that part's alone.
    constexpr float kVertexGrey = 0.5f;
    const bool apart = cooked.vertex_on_map != cooked.vertex_on_base;
    const float on_gain = apart && cooked.vertex_on_map ? kVertexGrey : 1.0f, on_base = apart && cooked.vertex_on_base ? kVertexGrey : 1.0f;
    float was_white[4], is_white[4];
    if (!rt_program_evaluate(words, count, env, seen, nullptr, was_white, 1.0f) ||
        !rt_program_evaluate(words, count, env, seen_live, live, is_white, 1.0f)) {
        return cooked_record;
    }
    float from[3], to[3];  // each channel's file and live colour, at whichever of the two the file shows more of it
    for (int c = 0; c < 3; ++c) {
        const bool at_white = was_white[c] > was[c];
        from[c] = at_white ? was_white[c] : was[c];
        to[c] = at_white ? is_white[c] : is[c];
    }
    // The program's colour with its map the grey of step `n`, as the screen holds it, in the art's encoding.
    const auto colour_at = [&](std::uint32_t n, const std::uint32_t* block, float out[3]) {
        float c[4] = {};
        rt_program_evaluate(words, count, env, block != nullptr ? seen_live : seen, block, c, static_cast<float>(n) / static_cast<float>(kSteps));
        for (int k = 0; k < 3; ++k) {
            out[k] = std::clamp(c[k], 0.0f, 1.0f);
        }
    };
    // The fit's texels: where a channel of the file's own colours is between its stops, a step past at each end. A grey
    // under them or over them says nothing of the blend, and over black to white a line lies far flatter than the cook's.
    float file[kSteps + 1u][3];
    std::uint32_t first = kSteps + 1u, last = 0u;
    for (std::uint32_t n = 0; n <= kSteps; ++n) {
        colour_at(n, nullptr, file[n]);
        for (const float v : file[n]) {
            if (v > kAlike && v < 1.0f - kAlike) {
                first = std::min(first, n);
                last = std::max(last, n);
            }
        }
    }
    const std::uint32_t lo = first > last ? 0u : first - std::min(first, 1u);
    const std::uint32_t hi = first > last ? kSteps : std::min(last + 1u, kSteps);
    float now[kSteps + 1u][3];
    bool unseen = true;  // a change only at greys the art does not use
    for (std::uint32_t n = lo; n <= hi; ++n) {
        colour_at(n, live, now[n]);
        for (int c = 0; c < 3; ++c) {
            unseen = unseen && std::fabs(now[n][c] - file[n][c]) < kAlike;
        }
    }
    if (unseen) {
        return cooked_record;
    }
    // The cook's lift: what the record shows of the file's texels over what the program does, over all the screen does not cut the
    // program at: past that the record's line runs on (a stump's bark, a dark map, came out salmon for brown).
    const float cook_gain[3] = {cooked.gain.x * on_gain, cooked.gain.y * on_gain, cooked.gain.z * on_gain};
    const float cook_base[3] = {cooked.base.x * on_base, cooked.base.y * on_base, cooked.base.z * on_base};
    const auto shown = [&](std::uint32_t n) { return 1.0f + (static_cast<float>(n) / static_cast<float>(kSteps) - 1.0f) * cooked.detail; };
    // Dark throughout, or at its brightest from under the mid grey on (white eyes): the rest of its texels say nothing of a blend.
    if (std::max({file[kSteps][0], file[kSteps][1], file[kSteps][2]}) < kDark || hi < kSteps / 2u) {
        return rt_record_live(cooked_record, from, to);
    }
    // All but black as the game has it now: black it is, where a line through its lightest texel would grey it.
    constexpr std::uint32_t kLight = kSteps * 3u / 4u;
    if (std::max({now[std::clamp(kLight, lo, hi)][0], now[std::clamp(kLight, lo, hi)][1], now[std::clamp(kLight, lo, hi)][2]}) < 0.5f * kDark) {
        pbr::SurfaceNumbers s = pbr::unpack_surface(rt_record_live(cooked_record, was, is));
        s.gain = s.base = {0.0f, 0.0f, 0.0f};
        return pbr::pack_surface(s);
    }
    bool white[3] = {true, true, true};  // a channel at its stop all over: nothing of its line runs on
    for (std::uint32_t n = lo; n <= hi; ++n) {
        for (int c = 0; c < 3; ++c) {
            white[c] = white[c] && file[n][c] >= 1.0f - kAlike;
        }
    }
    float held = 0.0f, whole = 0.0f;
    for (std::uint32_t n = lo; n <= hi; ++n) {
        for (int c = 0; c < 3; ++c) {
            const bool cut = file[n][c] >= 1.0f - kAlike && file[n > lo ? n - 1u : n][c] >= 1.0f - kAlike && file[n < hi ? n + 1u : n][c] >= 1.0f - kAlike;
            const float counts = cut && !white[c] ? 0.0f : file[n][c];
            held += std::max(cook_gain[c] * shown(n) + cook_base[c], 0.0f) * counts;
            whole += file[n][c] * counts;
        }
    }
    const float lift = std::clamp(whole > 0.0f ? held / whole : 1.0f, 0.25f, 4.0f);
    // What rt_record_live does to a light that follows the colour stays; the gain and the base are the fit's.
    pbr::SurfaceNumbers s = pbr::unpack_surface(rt_record_live(cooked_record, from, to));
    // Least squares, a channel at a time, over what the record shows of each texel (pbr_art_texel), the trapezoid's way:
    // each end counts half, standing for half a step. Counted whole, the top one flattens the line and dims a cap.
    const auto weight = [&](std::uint32_t n) { return n == lo || n == hi ? 0.5f : 1.0f; };
    const float points = static_cast<float>(hi - lo);  // their weights' sum
    float mean = 0.0f;
    for (std::uint32_t n = lo; n <= hi; ++n) {
        mean += weight(n) * shown(n) / points;
    }
    struct Line {
        float level, slope;  // the colour at the texels' mean, and its rise over them
    };
    const auto line_of = [&](const float (&colours)[kSteps + 1u][3], int c) {
        float level = 0.0f, spread = 0.0f, along = 0.0f;
        for (std::uint32_t n = lo; n <= hi; ++n) {
            const float off = shown(n) - mean;
            level += weight(n) * lift * colours[n][c] / points;
            spread += weight(n) * off * off;
            along += weight(n) * off * lift * colours[n][c];
        }
        return Line{level, spread > 1e-6f ? std::clamp(along / spread, -kMostTimes, kMostTimes) : 0.0f};
    };
    // One way for every value the game gives. The line fitted to the file's own colours is not quite the cook's: what is between
    // the two is carried, times what the channel became, whole while its colours are the file's times one share (at the file's
    // own the record is the cook's, a fade is one share of the whole of it), evenly less as they part from that, none once a texel
    // is kBlend from it. With a fade told from a blend by a bar instead (two parts in 255 between the shares at a mid grey and at
    // white), a colour the game walked past it by one part in 255 changed what is shown by up to 62 more than its own.
    float* const gain[3] = {&s.gain.x, &s.gain.y, &s.gain.z};
    float* const base[3] = {&s.base.x, &s.base.y, &s.base.z};
    for (int c = 0; c < 3; ++c) {
        const Line then = line_of(file, c), line = line_of(now, c);
        const float share = then.level >= lift * kDark ? std::clamp(line.level / then.level, 0.0f, kMostTimes) : 1.0f;
        float off = 0.0f;  // the farthest a texel is from the file's colour times the share
        for (std::uint32_t n = lo; n <= hi; ++n) {
            off = std::max(off, std::fabs(now[n][c] - share * file[n][c]));
        }
        const float carried = share * std::max(1.0f - off / kBlend, 0.0f);
        const float gained = line.slope + carried * (cook_gain[c] - then.slope);
        const float based_on = line.level - line.slope * mean + carried * (cook_base[c] - (then.level - then.slope * mean));
        // A colour the game adds makes no texel darker. Where the vertex colour is on one part, its grey ends the fit at half the
        // map, and past the white stop the line lies flat: a bomb's brass key gained no red as its body turned red.
        float dips = apart ? 0.0f : kDark;
        for (std::uint32_t n = lo; n <= hi; ++n) {
            dips = std::max(dips, file[n][c] - now[n][c]);
        }
        const float whole_gain = gained / on_gain, whole_base = based_on / on_base;
        const float short_of = cook_gain[c] / on_gain + cook_base[c] / on_base - (whole_gain + whole_base);
        const float added = std::max(1.0f - dips / kDark, 0.0f) * std::clamp(10.0f * now[hi][c] - 9.0f, 0.0f, 1.0f);  // evenly, and at the stop alone
        *gain[c] = std::clamp(whole_gain + std::max(short_of, 0.0f) * added, -kMostTimes, kMostTimes);
        *base[c] = std::clamp(whole_base, -kMostTimes, kMostTimes);
    }
    return pbr::pack_surface(s);
}
}  // namespace

pbr::SurfaceRecord rt_record_program(const pbr::SurfaceRecord& cooked_record, const std::uint32_t* words, std::size_t count, std::uint32_t env,
                                     const std::uint32_t* live) noexcept {
    // Under a quarter of what the file's program shows at its brightest the shine goes with the rest, and is gone at black.
    constexpr float kFades = 0.25f;
    const pbr::SurfaceRecord record = record_in_colour(cooked_record, words, count, env, live);
    float was[4], is[4];  // the painted reflection white
    if (words == nullptr || live == nullptr || count < kRtProgramHeadWords ||
        !rt_program_evaluate(words, count, env, 1.0f, nullptr, was, 1.0f) || !rt_program_evaluate(words, count, env, 1.0f, live, is, 1.0f)) {
        return record;
    }
    const auto brightest = [](const float (&c)[4]) { return std::clamp(std::max({c[0], c[1], c[2]}), 0.0f, 1.0f); };
    const float full = brightest(was), share = full > 0.0f ? std::min(brightest(is) / full, 1.0f) : 1.0f;
    const float shine = std::min(share / kFades, 1.0f);
    if (!(shine < 1.0f)) {
        return record;
    }
    pbr::SurfaceNumbers s = pbr::unpack_surface(record);
    s.ior = 1.0f + (s.ior - 1.0f) * shine;  // at 1 it mirrors nothing (surface_closure.hlsli)
    s.metalness *= shine;                    // a metal's own colour has the share already
    s.coat *= shine;
    s.sheen = s.sheen * shine;
    return pbr::pack_surface(s);
}

std::uint32_t rt_look_of_record(std::uint32_t look, const pbr::SurfaceRecord& record) noexcept {
    const std::uint32_t klass = look & 255u;
    if (klass == kRtmtGlass || klass == kRtmtTranslucent || klass == kRtmtWater || klass == kRtmtWaterFoam) {
        return look;
    }
    return (look & 0xFFFFu) | (record.words[3] & 0xFFFFu) << 16u;  // roughness, then metal: the same order in both
}

namespace {

// What a record lets through, where that has a hue: the game's own colour of the stone or the glass.
std::optional<std::array<float, 3>> gem_through(const pbr::SurfaceNumbers& s) {
    const std::array<float, 3> through = {std::max(s.through.x, 0.0f), std::max(s.through.y, 0.0f), std::max(s.through.z, 0.0f)};
    const float high = std::max({through[0], through[1], through[2]}), low = std::min({through[0], through[1], through[2]});
    if (high < 0.05f || high - low < 0.05f * high) {
        return std::nullopt;
    }
    return through;
}

std::uint32_t coloured(std::uint32_t colour, const std::array<float, 3>& hue) {
    const float high = std::max({hue[0], hue[1], hue[2]});
    colour &= 0xFF000000u;
    for (std::uint32_t c = 0u; c < 3u; ++c) {
        colour |= static_cast<std::uint32_t>(std::lround(255.0f * std::min(hue[c] / high, 1.0f))) << (8u * c);
    }
    return colour;
}

// A gem all of whose colour is its record's gain: that gain, where it has a hue, or where `grey` a grey one as well.
std::optional<std::array<float, 3>> gem_gain(const pbr::SurfaceNumbers& s, const pbr::SurfaceRecord& record, bool grey) {
    if ((record.words[11] & pbr::kNoTexture) != pbr::kNoTexture || s.vertex_on_map || s.vertex_on_base) {
        return std::nullopt;  // its colour is in its map or its vertices: the pixel's own paint gives it
    }
    const std::array<float, 3> gain = {std::max(s.gain.x, 0.0f), std::max(s.gain.y, 0.0f), std::max(s.gain.z, 0.0f)};
    const float high = std::max({gain[0], gain[1], gain[2]}), low = std::min({gain[0], gain[1], gain[2]});
    if (high < 0.05f || (!grey && high - low < 0.05f * high)) {
        return std::nullopt;  // no hue of its own: a clear or white gem
    }
    return gain;
}

}  // namespace

bool rt_near_hull(const RtHull& walls, const RtHull& sheen) noexcept {
    constexpr float kFit = 0.06f;  // a sheen lies up to a twentieth of the crystal's size off its walls
    if (walls.corners < 12u || walls.corners != sheen.corners || !(walls.volume > 0.0) || !(sheen.volume < 0.0)) {
        return false;
    }
    for (unsigned k = 0; k < 3u; ++k) {
        const float slack = kFit * (walls.max[k] - walls.min[k]);
        if (std::abs(walls.min[k] - sheen.min[k]) > slack || std::abs(walls.max[k] - sheen.max[k]) > slack) {
            return false;
        }
    }
    return true;
}

bool rt_inner_wall(const RtHull& walls, const RtHull& inner) noexcept {
    if (inner.corners < 12u || !(walls.volume > 0.0) || !(inner.volume > 0.0)) {
        return false;
    }
    for (unsigned k = 0; k < 3u; ++k) {
        const float size = walls.max[k] - walls.min[k], in = inner.max[k] - inner.min[k];
        if (inner.min[k] < walls.min[k] || inner.max[k] > walls.max[k] || in < 0.85f * size || in > 0.99f * size) {
            return false;
        }
    }
    return true;
}

bool rt_is_gem(std::uint32_t look, std::uint32_t index) noexcept {
    return (look & 255u) == kRtmtGlass && (index >> 12u & 255u) >= kRtGemLeast;
}

void rt_gem(bool drawn_solid, std::uint32_t& colour, std::uint32_t& index, std::uint32_t& optics, pbr::SurfaceRecord& record) noexcept {
    pbr::SurfaceNumbers s = pbr::unpack_surface(record);
    const std::optional<std::array<float, 3>> through = drawn_solid ? std::nullopt : gem_through(s);
    // One drawn solid is its gain, grey too: a silver Star Bit (128 128 128) kept the orange its file holds.
    const std::optional<std::array<float, 3>> hue = through ? through : gem_gain(s, record, drawn_solid);
    const std::uint32_t r = colour & 255u, g = colour >> 8u & 255u, b = colour >> 16u & 255u;
    const std::uint32_t most = std::max({r, g, b}), least = std::min({r, g, b});
    // Else a row with a colour of its own keeps it, and of a black or white one the clear layer takes the pixel's paint.
    if (hue && (drawn_solid || through || (index & 255u) >= 128u || (most - least <= 8u && most >= 16u && least < 0xF0u))) {
        colour = coloured(colour, *hue);
    }
    const auto byte_of = [](float share, float most_of) { return static_cast<std::uint32_t>(std::lround(share * most_of)); };
    const std::uint32_t row_body = optics >> 8u & 255u;  // 1 + its share of 254; 0: the row names none
    const bool deep = !drawn_solid && (index & 255u) >= 128u && row_body != 0u && row_body <= kRtGemDeepRow;
    const RtGemLaw& law = deep ? kRtGemDeep : drawn_solid || (index & 255u) >= 128u ? kRtGemDyed : kRtGemClear;
    const float kept = static_cast<float>(index & 255u) / 255.0f;
    const float shown = &law == &kRtGemClear ? std::clamp(kept * kRtGemShown / kRtGemKeep, kRtGemShown, 1.0f) : 1.0f;
    index = (index & ~(255u << 12u | 255u)) | kRtGemIndex << 12u | (drawn_solid ? 255u : byte_of(law.tint * shown, 255.0f));
    if ((optics & 0xFF00u) != kRtGemHollow) {
        optics = (optics & ~(255u << 8u)) | (byte_of(law.body, 254.0f) + 1u) << 8u;
    }
    if (!drawn_solid) {
        return;
    }
    constexpr float kGlint = 50.0f;  // half of white times the stone's colour, as every body lit from inside (glow_face.rs BODY_MOST)
    s.transport = pbr::Transport::Opaque;
    s.through = {0.0f, 0.0f, 0.0f};
    s.depth = 0.0f;
    s.roughness = 0.08f;
    s.metalness = 0.0f;
    s.emission = {kGlint, kGlint, kGlint};
    record = pbr::pack_surface(s);
}

void rt_glass_hue(std::uint32_t look, std::uint32_t& colour, std::uint32_t& index, const pbr::SurfaceRecord& record) noexcept {
    constexpr std::uint32_t kPastWater = 35u;  // hundredths over 1: ice is 31, water 33
    if ((look & 255u) != kRtmtGlass || (index >> 12u & 255u) < kPastWater || rt_is_gem(look, index)) {
        return;
    }
    if (const std::optional<std::array<float, 3>> hue = gem_through(pbr::unpack_surface(record))) {
        colour = coloured(colour, *hue);
        index = (index & ~255u) | 254u;  // all of it; 255 marks a solid gem
    }
}

std::uint32_t RtRecordList::add(const pbr::SurfaceRecord& record) {
    std::uint64_t sum = 0xCBF29CE484222325ull;
    for (const std::uint32_t word : record.words) {
        sum = (sum ^ word) * 0x100000001B3ull;
    }
    std::uint32_t& last = first_[sum];
    for (std::uint32_t n = last; n != 0u; n = next_[n - 1u]) {
        if (records_[n - 1u] == record) {
            return n - 1u;
        }
    }
    records_.push_back(record);
    next_.push_back(last);
    last = static_cast<std::uint32_t>(records_.size());
    return last - 1u;
}

std::uint32_t RtRecordList::append_to(std::vector<std::uint32_t>& items) const {
    constexpr std::size_t kWords = sizeof(pbr::SurfaceRecord) / sizeof(std::uint32_t);
    items.resize((items.size() + kWords - 1u) / kWords * kWords);
    const auto first = static_cast<std::uint32_t>(items.size() / kWords);
    for (const pbr::SurfaceRecord& record : records_) {
        items.insert(items.end(), std::begin(record.words), std::end(record.words));
    }
    return first;
}

}  // namespace galaxy::render::core

#if !defined(NEBULA_GPU_D3D11) && !defined(__ANDROID__)
namespace galaxy::render::rt {

void set_rt_surfaces(std::string_view bytes) {
    std::string why;
    if (core::surfaces().open(bytes, why)) {
        std::fprintf(stderr, "[rt] the pak's surfaces: %zu records\n", core::rt_surfaces().record_count());
    } else {
        std::fprintf(stderr, "[rt] no surfaces' section (%s): each draw goes by its own words\n", why.c_str());
    }
}

}  // namespace galaxy::render::rt
#endif
