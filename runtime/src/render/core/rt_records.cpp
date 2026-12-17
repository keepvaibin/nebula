// SPDX-License-Identifier: GPL-3.0-only
#include "render/core/rt_records.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "galaxy/render/rt/rt_stage.h"
#include "render/core/rt_stages.h"

namespace galaxy::render::core {

bool RtSurfaces::open(std::string_view bytes, std::string& why) {
    pak_.reset();
    keys_.clear();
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
    std::unordered_map<std::uint32_t, pbr::StageLight::Sun> keys;
    for (const pbr::PakStage& stage : pak->stages()) {
        const std::string_view name(stage.name, std::find(std::begin(stage.name), std::end(stage.name), '\0') - std::begin(stage.name));
        const std::optional<pbr::StageLight> light = pbr::StageLight::resolve(stage.celestial, stage.sky, why);
        if (!light) {
            why = std::string(name) + ": " + why;
            return false;
        }
        keys.emplace(rt_stage_hash(name), light->key());
    }
    keys_ = std::move(keys);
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

std::optional<pbr::StageLight::Sun> RtSurfaces::key(std::uint32_t stage) const noexcept {
    const auto it = keys_.find(stage);
    return stage != 0u && it != keys_.end() ? std::optional(it->second) : std::nullopt;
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
            const float times = std::clamp(live[c] / cooked[c], 0.0f, kMostTimes);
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
