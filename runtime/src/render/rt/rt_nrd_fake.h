// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A stand-in for the built-in denoiser's plug-in (galaxy/render/rt/rt_nrd_abi.h), for tests of what drives it: three programs, a few pictures of its own, and
// the settings it was given. It refuses what the interface forbids.

#include "galaxy/render/rt/rt_nrd_library.h"

#include <cmath>
#include <cstdint>
#include <iterator>

struct NebulaNrdInstance {
    std::uint32_t width = 0u, height = 0u, flags = 0u;
    NebulaNrdCommonSettings common{};
    NebulaNrdReblurSettings light{};
    NebulaNrdSigmaSettings sun{};
    std::uint32_t frames = 0u;
};

namespace galaxy::render::rt::fake {

struct NrdLog {
    std::uint32_t created = 0u, destroyed = 0u;
    NebulaNrdInstance last{};      // as it was at its last settings or dispatches
    bool refuse_create = false, refuse_common = false;
    std::uint32_t strange_picture = 0u;  // a picture the renderer has no name for, in the light's first dispatch
};
inline NrdLog g_nrd;

inline constexpr std::uint8_t kNrdCode[4] = {'c', 'o', 'd', 'e'};
inline constexpr NebulaNrdCode kNrdBytes = {kNrdCode, sizeof(kNrdCode)};
inline constexpr NebulaNrdPipeline kNrdQuality[] = {
    {"light_first", kNrdBytes, kNrdBytes, "light_first", 8u, 2u, 1u, 8u, 8u},
    {"light_last", kNrdBytes, kNrdBytes, "light_last", 1u, 2u, 1u, 8u, 8u},
    {"sun", kNrdBytes, kNrdBytes, "sun", 4u, 1u, 1u, 8u, 8u},
    {"light_validation", kNrdBytes, kNrdBytes, "light_validation", 3u, 1u, 1u, 8u, 8u},
};
inline constexpr NebulaNrdPipeline kNrdFast[] = {
    {"light_first_fast", kNrdBytes, kNrdBytes, "light_first_fast", 8u, 2u, 1u, 8u, 8u},
    {"light_last_fast", kNrdBytes, kNrdBytes, "light_last_fast", 1u, 2u, 1u, 8u, 8u},
    {"sun", kNrdBytes, kNrdBytes, "sun", 4u, 1u, 1u, 8u, 8u},
    {"light_validation", kNrdBytes, kNrdBytes, "light_validation", 3u, 1u, 1u, 8u, 8u},
};
inline constexpr NebulaNrdPoolPicture kNrdKept[] = {{NEBULA_NRD_FORMAT_R32_SFLOAT, 1u}, {NEBULA_NRD_FORMAT_RGBA16_SFLOAT, 1u}};
inline constexpr NebulaNrdPoolPicture kNrdWork[] = {{NEBULA_NRD_FORMAT_RGBA16_SFLOAT, 1u}, {NEBULA_NRD_FORMAT_R8_UNORM, 1u}, {NEBULA_NRD_FORMAT_RG8_UNORM, 16u}};
inline constexpr NebulaNrdBinding kNrdFirst[] = {
    {NEBULA_NRD_IN_MOTION, 0u}, {NEBULA_NRD_IN_NORMAL_ROUGHNESS, 0u}, {NEBULA_NRD_IN_VIEW_Z, 0u}, {NEBULA_NRD_IN_DIFFUSE, 0u}, {NEBULA_NRD_IN_SPECULAR, 0u},
    {NEBULA_NRD_IN_DIFFUSE_CONFIDENCE, 0u}, {NEBULA_NRD_IN_SPECULAR_CONFIDENCE, 0u}, {NEBULA_NRD_PERMANENT, 1u}, {NEBULA_NRD_TRANSIENT, 0u}, {NEBULA_NRD_TRANSIENT, 2u}};
inline constexpr NebulaNrdBinding kNrdLast[] = {{NEBULA_NRD_TRANSIENT, 0u}, {NEBULA_NRD_OUT_DIFFUSE, 0u}, {NEBULA_NRD_OUT_SPECULAR, 0u}};
inline constexpr NebulaNrdBinding kNrdSun[] = {
    {NEBULA_NRD_IN_VIEW_Z, 0u}, {NEBULA_NRD_IN_NORMAL_ROUGHNESS, 0u}, {NEBULA_NRD_IN_PENUMBRA, 0u}, {NEBULA_NRD_IN_TRANSLUCENCY, 0u}, {NEBULA_NRD_OUT_SHADOW, 0u}};
inline constexpr NebulaNrdBinding kNrdShown[] = {
    {NEBULA_NRD_IN_VIEW_Z, 0u}, {NEBULA_NRD_IN_MOTION, 0u}, {NEBULA_NRD_IN_DIFFUSE, 0u}, {NEBULA_NRD_OUT_VALIDATION, 0u}};
inline constexpr std::uint32_t kNrdConstants[3][5] = {{1u, 2u, 3u, 4u, 5u}, {6u, 7u, 8u, 9u, 10u}, {11u, 12u, 13u, 14u, 15u}};

inline bool nrd_finite(const float (&m)[16]) {
    float sum = 0.0f;
    for (const float v : m) {
        sum += std::fabs(v);
    }
    return std::isfinite(sum) && sum > 0.0f;
}

inline const NrdLibrary& nrd_stand_in() {
    static const NrdLibrary library = [] {
        NrdLibrary l;
        l.abi_version = []() -> std::uint32_t { return NEBULA_NRD_ABI_VERSION; };
        l.create = [](std::uint32_t width, std::uint32_t height, std::uint32_t flags, NebulaNrdInstance** out) -> std::int32_t {
            if (g_nrd.refuse_create || width == 0u || height == 0u || out == nullptr) {
                return NEBULA_NRD_FAILED;
            }
            *out = new NebulaNrdInstance{width, height, flags};
            ++g_nrd.created;
            return NEBULA_NRD_OK;
        };
        l.destroy = [](NebulaNrdInstance* instance) {
            g_nrd.destroyed += instance != nullptr ? 1u : 0u;
            delete instance;
        };
        l.get_desc = [](const NebulaNrdInstance* instance, NebulaNrdDesc* out) -> std::int32_t {
            if (instance == nullptr || out == nullptr || out->struct_size != sizeof(NebulaNrdDesc)) {
                return NEBULA_NRD_BAD_ARGUMENT;
            }
            *out = {sizeof(NebulaNrdDesc), "main"};
            out->pipelines = (instance->flags & NEBULA_NRD_PERFORMANCE_MODE) != 0u ? kNrdFast : kNrdQuality;
            out->pipeline_count = static_cast<std::uint32_t>(std::size(kNrdQuality));
            out->permanent = kNrdKept;
            out->permanent_count = static_cast<std::uint32_t>(std::size(kNrdKept));
            out->transient = kNrdWork;
            out->transient_count = static_cast<std::uint32_t>(std::size(kNrdWork));
            out->constants_max = 32u;
            out->constants_sampler_space = 1u;
            return NEBULA_NRD_OK;
        };
        l.set_common = [](NebulaNrdInstance* instance, const NebulaNrdCommonSettings* s) -> std::int32_t {
            if (g_nrd.refuse_common || s->struct_size != sizeof(*s) || s->size[0] != instance->width || s->size[1] != instance->height || s->used[0] == 0u ||
                s->used[1] == 0u || s->used[0] > s->size[0] || s->used[1] > s->size[1] || s->used_before[0] == 0u || !nrd_finite(s->view_to_clip) ||
                !nrd_finite(s->view_to_clip_before) || !nrd_finite(s->world_to_view) || !nrd_finite(s->world_to_view_before) || !(s->range > 0.0f) ||
                std::fabs(s->jitter[0]) > 0.5f || std::fabs(s->jitter[1]) > 0.5f) {
                return NEBULA_NRD_BAD_ARGUMENT;
            }
            instance->common = *s;
            g_nrd.last = *instance;
            return NEBULA_NRD_OK;
        };
        l.set_reblur = [](NebulaNrdInstance* instance, const NebulaNrdReblurSettings* s) -> std::int32_t {
            if (s->struct_size != sizeof(*s) || !(s->hit_distance[0] > 0.0f) || !(s->hit_distance[1] > 0.0f) || !(s->hit_distance[2] >= 1.0f) ||
                (s->checkerboard != 0u && (instance->flags & NEBULA_NRD_CHECKERBOARD) == 0u)) {
                return NEBULA_NRD_BAD_ARGUMENT;
            }
            instance->light = *s;
            g_nrd.last = *instance;
            return NEBULA_NRD_OK;
        };
        l.set_sigma = [](NebulaNrdInstance* instance, const NebulaNrdSigmaSettings* s) -> std::int32_t {
            const float length = s->to_light[0] * s->to_light[0] + s->to_light[1] * s->to_light[1] + s->to_light[2] * s->to_light[2];
            if (s->struct_size != sizeof(*s) || std::fabs(length - 1.0f) > 0.01f) {
                return NEBULA_NRD_BAD_ARGUMENT;
            }
            instance->sun = *s;
            g_nrd.last = *instance;
            return NEBULA_NRD_OK;
        };
        l.get_dispatches = [](NebulaNrdInstance* instance, std::uint32_t denoisers, const NebulaNrdDispatch** out, std::uint32_t* count) -> std::int32_t {
            static NebulaNrdDispatch list[4];
            static NebulaNrdBinding first[std::size(kNrdFirst)];
            std::uint32_t at = 0u;
            const std::uint32_t groups_x = (instance->common.used[0] + 7u) / 8u, groups_y = (instance->common.used[1] + 7u) / 8u;
            if ((denoisers & NEBULA_NRD_SUN) != 0u) {
                list[at++] = {"the sun", 2u, kNrdSun, static_cast<std::uint32_t>(std::size(kNrdSun)), kNrdConstants[2], 20u, 0u, groups_x, groups_y};
            }
            if ((denoisers & NEBULA_NRD_LIGHT) != 0u) {
                std::copy(std::begin(kNrdFirst), std::end(kNrdFirst), first);
                first[0].picture = g_nrd.strange_picture != 0u ? g_nrd.strange_picture : first[0].picture;
                list[at++] = {"first", 0u, first, static_cast<std::uint32_t>(std::size(kNrdFirst)), kNrdConstants[0], 20u, 0u, groups_x, groups_y};
                list[at++] = {"last", 1u, kNrdLast, static_cast<std::uint32_t>(std::size(kNrdLast)), kNrdConstants[0], 20u, 1u, groups_x, groups_y};
                if (instance->common.validation != 0u) {
                    list[at++] = {"shown", 3u, kNrdShown, static_cast<std::uint32_t>(std::size(kNrdShown)), kNrdConstants[1], 20u, 0u, groups_x, groups_y};
                }
            }
            ++instance->frames;
            g_nrd.last = *instance;
            *out = list;
            *count = at;
            return NEBULA_NRD_OK;
        };
        l.get_metal_library = [](const void** bytes, std::uint64_t* size) -> std::int32_t {
            *bytes = kNrdCode;
            *size = sizeof(kNrdCode);
            return NEBULA_NRD_OK;
        };
        return l;
    }();
    return library;
}

// The stand-in in the plug-in's place, for a scope; at its end there is none.
class ScopedNrd {
public:
    ScopedNrd() {
        g_nrd = {};
        use_nrd_library(&nrd_stand_in());
    }
    ~ScopedNrd() { use_nrd_library(nullptr); }
    ScopedNrd(const ScopedNrd&) = delete;
    ScopedNrd& operator=(const ScopedNrd&) = delete;
};

}  // namespace galaxy::render::rt::fake
