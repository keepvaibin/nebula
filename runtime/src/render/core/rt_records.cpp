// SPDX-License-Identifier: GPL-3.0-only
#include "render/core/rt_records.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "galaxy/render/rt/rt_stage.h"
#include "render/core/rt_emitters.h"
#include "render/core/rt_stages.h"

namespace galaxy::render::core {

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
        RtStageRecord record{light->key(), {}, stage.celestial.exposure_low, stage.celestial.exposure_high};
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

RtStageLight rt_stage_light(const RtStageRecord* record, const RtStage& row, const float* dome) noexcept {
    constexpr float kLuma[3] = {0.2126f, 0.7152f, 0.0722f};
    // The least light of the lighting sky: open space's starlight, so a silhouette under a black sky is never quite black.
    constexpr float kStarlight = 0.004f;
    // How much of a painted sky's saturation its light keeps and its bluest channel against its reddest, at most: a painted
    // sky's pure blue over every shade turned sand mint and stone violet. The sky's light at which its hue is the shade's
    // whole, as a share of the lighting sky's: the rest is no sky's light, and even (Battlerock's dim green nebula turned its
    // brown rock blue).
    constexpr float kHue = 0.55f, kRatio = 2.2f, kLitShare = 1.0f;
    float sun[3] = {1.0f, 1.0f, 1.0f}, level = 1.0f;
    const bool lit = record == nullptr || record->key.body != pbr::kNoSun;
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
            const float white = std::clamp(shown, std::max(record->white_low, 1.0f), std::max(record->white_high, 1.0f));
            level = shown / white;
        }
    }
    float hue[3] = {1.0f, 1.0f, 1.0f};
    const float share_of_white = lit ? kRtSkyShare : kRtRoomShare;
    const float sky_level = share_of_white * level * std::max(row.sky_gain, 0.0f);
    const float recorded[3] = {record != nullptr ? record->sky.x : 0.0f, record != nullptr ? record->sky.y : 0.0f, record != nullptr ? record->sky.z : 0.0f};
    const float* shows = record != nullptr ? recorded : dome;
    if (shows != nullptr) {
        const float gives = kLuma[0] * shows[0] + kLuma[1] * shows[1] + kLuma[2] * shows[2];
        if (gives > 1e-5f && std::isfinite(gives)) {
            rt_sky_hue(shows, kHue, kRatio, hue);
            const float share = std::clamp(gives / (kLitShare * std::max(sky_level, 1e-6f)), 0.0f, 1.0f) * std::clamp(row.sky_hue, 0.0f, 1.0f);
            for (float& c : hue) {
                c = 1.0f + (c - 1.0f) * share;
            }
        }
    }
    // The row's ambient gain is on the display's encoding of the share, as the art names an ambient: a doubling there is more
    // than fourfold the light.
    const float encoded = (1.055f * std::pow(share_of_white, 1.0f / 2.4f) - 0.055f) * std::max(row.ambient_gain, 0.0f);
    const float gained = encoded <= 0.04045f ? encoded / 12.92f : std::pow((encoded + 0.055f) / 1.055f, 2.4f);
    RtStageLight out{};
    for (int c = 0; c < 3; ++c) {
        out.sun[c] = lit ? sun[c] * (1.0f - kRtSkyShare) * level * std::max(row.sun_gain, 0.0f) : 0.0f;
        out.sky[c] = std::max(hue[c] * gained / share_of_white * sky_level, kStarlight);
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
            // times that on a blue one.
            const float times = std::max(live[c] / cooked[c], 0.0f);
            *gain[c] = std::clamp(*gain[c] * times, -kMostTimes, kMostTimes);
            *base[c] = std::clamp(*base[c] * times, -kMostTimes, kMostTimes);
        } else if (!own_metal) {
            *base[c] = std::clamp(*base[c] + live[c] - cooked[c], -kMostTimes, kMostTimes);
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

std::uint32_t rt_look_of_record(std::uint32_t look, const pbr::SurfaceRecord& record) noexcept {
    const std::uint32_t klass = look & 255u;
    if (klass == kRtmtGlass || klass == kRtmtTranslucent || klass == kRtmtWater || klass == kRtmtWaterFoam) {
        return look;
    }
    return (look & 0xFFFFu) | (record.words[3] & 0xFFFFu) << 16u;  // roughness, then metal: the same order in both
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
