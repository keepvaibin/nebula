// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The world lights of a frame (WorldLight, below): the rules whatever reads them relies on,
// checked, and what a run's lists held. No GPU, no Windows: tested offline.

#include <cstdint>

namespace galaxy::render::core {

// The frame list no longer carries world lights: E13a stage 3 took NebulaFrameWorldLight, NebulaFrameLightOwner and the lists' stage
// light out of nebula_frame_list.h with the game's signals that filled them. The tracer's light tables (spec 3.1, 3.6) still want
// them, so their shape stays here, in the names they had, for whatever feeds them again; today nothing does, and RenderCore hands
// the tracer an empty list (rt_glue.cpp).
enum : std::uint32_t {
    kWorldLightKey = 0,   // an area's light for one kind of actor: its first light (light 0 of the sets it fills)
    kWorldLightFill,      // and its second (light 1)
    kWorldLightPoint,     // the game's one point light (light 4): `reach` the distance where it halves
    kWorldLightRequest,   // an actor's request for that light, chosen or not: every lamp of the scene
    kWorldLightSun,       // the sun's model: `position` the unit direction from the camera to it, `reach` its distance
    kWorldLightStarCore,  // a glowing core: its place, `reach` its scale
    kWorldLightKindCount,
};
enum : std::uint32_t {
    kWorldLightFollowsCamera = 1u << 0,  // `position` is in the scene camera's eye space and moves with it
};
struct WorldLight {
    std::uint64_t id;
    std::uint32_t kind;   // kWorldLight*
    std::uint32_t flags;  // kWorldLightFollowsCamera
    float color[3];
    float reach;
    float position[3];
    float reserved;
};
// Whose lights a light set holds: `actor_light` the world lights `actor_light` (key) and `actor_light + 1` (fill), 0 none.
struct LightOwner {
    std::uint64_t actor_light;
    std::uint64_t point_light;
    float ambient[3];
    std::uint32_t kind;
};
// What the checks read of a frame's lights: the ascending-by-id lights, the sets' owners, the stage's light.
struct WorldLightList {
    const WorldLight* world_lights = nullptr;
    std::uint32_t world_light_count = 0u;
    const LightOwner* light_set_owners = nullptr;
    std::uint32_t light_set_count = 0u;
    std::uint32_t stage_light_known = 0u;
    std::uint64_t stage_light = 0u;
};

// What a list breaks, by rule; all zero when it keeps every one.
struct WorldLightFaults {
    std::uint32_t order = 0u;         // ids not ascending, or one id twice
    std::uint32_t kind = 0u;          // a kind that is none of kWorldLight*
    std::uint32_t values = 0u;        // a colour, place or reach that is not finite
    std::uint32_t owner = 0u;         // a light set's owner names a world light the list does not hold
    std::uint32_t stage = 0u;         // the stage light is known but its two lights are not in the list
    std::uint32_t changed_kind = 0u;  // an id that was another kind of light on the list before
    [[nodiscard]] std::uint32_t total() const noexcept { return order + kind + values + owner + stage + changed_kind; }
};

// The world light `id` of `list`, or null.
[[nodiscard]] const WorldLight* find_world_light(const WorldLightList& list, std::uint64_t id) noexcept;

// `list` against the rules, and against the list `before` it (null: none).
[[nodiscard]] WorldLightFaults check_world_lights(const WorldLightList& list, const WorldLightList* before) noexcept;

// What the lists of a run held (--diagnostics rt-inputs).
struct WorldLightStats {
    std::uint64_t lists = 0u, lights = 0u, faults = 0u;
    std::uint32_t most = 0u;
    std::uint64_t by_kind[kWorldLightKindCount]{};
    std::uint64_t keys_following = 0u;  // key lights whose place moves with the camera
    std::uint64_t lists_with_stage = 0u;

    void add(const WorldLightList& list, const WorldLightList* before) noexcept;
    // One line to the log, then the counts start again.
    void report() noexcept;
};

}  // namespace galaxy::render::core
