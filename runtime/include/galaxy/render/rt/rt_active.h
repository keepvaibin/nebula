// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The one gate in front of everything ray tracing does (spec row 14, "zero overhead when off"). rt_active() is true only
// while a tracer back end is started on a device that reports what tracing needs (rt_caps.h) and the player's setting
// asks for it. Every back end's start() asks rt_start_allowed() first, so with the setting off, on a device that cannot
// trace, or in a build with no tracer shaders, nothing is made: no pages, no images, no buffers, no pipelines. The frame
// graph's tracer passes are scheduled only under rt_active().
//
// Direct3D 11 and Android builds compile none of this: rt_active() is a constant false there, the setters do nothing, and
// no tracer source is built into those renderers (rt_sources.cmake). Any thread may ask; the setters and a back end's
// start and stop belong to the render thread.

#include "galaxy/render/gpu_api.h"
#include "galaxy/render/rt/rt_caps.h"

namespace galaxy::render::rt {

// Whether this build can hold a tracer at all: Direct3D 12, Vulkan and Metal builds, not Direct3D 11 or Android.
#if defined(NEBULA_GPU_D3D11) || defined(__ANDROID__)
inline constexpr bool kRtCompiledIn = false;
#else
inline constexpr bool kRtCompiledIn = true;
#endif

#if defined(NEBULA_GPU_D3D11) || defined(__ANDROID__)
inline void set_rt_wanted(bool) noexcept {}
[[nodiscard]] constexpr bool rt_wanted() noexcept { return false; }
inline void set_rt_ahead(bool) noexcept {}
[[nodiscard]] constexpr bool rt_makes_pipelines() noexcept { return false; }
[[nodiscard]] constexpr bool rt_active() noexcept { return false; }
[[nodiscard]] constexpr bool rt_start_allowed(const char*) noexcept { return false; }
[[nodiscard]] constexpr bool rt_will_trace() noexcept { return false; }
inline void set_rt_warming(bool) noexcept {}
inline void set_rt_left_out(bool) noexcept {}
[[nodiscard]] constexpr bool rt_warming() noexcept { return false; }
inline void note_backend_started() noexcept {}
inline void note_backend_stopped() noexcept {}
#else
// The player's setting (ray tracing on), as the renderer reads it from the render config: set it before a back end starts.
void set_rt_wanted(bool wanted) noexcept;
[[nodiscard]] bool rt_wanted() noexcept;

// The setting is off and the first start makes the tracer's pipelines all the same, for the driver's cache alone: a back end may
// start (rt_start_allowed) and nothing is traced. Set before it starts, off when it stops.
void set_rt_ahead(bool ahead) noexcept;
// Wanted or made ahead, on a device that can trace: the raster's visibility forms are made with the tracer's.
[[nodiscard]] bool rt_makes_pipelines() noexcept;

// The back end is started and makes its structures, images and water ahead while the raster draws (core/rt_warming.h): held from
// before the back end starts until that is done, so no renderer takes a frame for a traced one before. Off when it stops.
void set_rt_warming(bool warming) noexcept;
[[nodiscard]] bool rt_warming() noexcept;

// The calling thread's walk draws a picture ray tracing has no part in (svc.display's, core/display_walk.cpp): rt_active() is
// false on that thread until it is said again.
void set_rt_left_out(bool out) noexcept;

// True while a back end is started and no longer warming, the device's record (set_rt_caps) says it can trace, and the setting
// is on.
[[nodiscard]] bool rt_active() noexcept;

// A back end's start() asks this first: the setting is on (or its pipelines are made ahead, set_rt_ahead) and the device's record says it can trace. False logs why (once
// a call, to stderr) and the back end makes nothing. `api` names the back end in the line.
[[nodiscard]] bool rt_start_allowed(const char* api);

// The setting is on and the device's record says it can trace (rt_start_allowed's test, without its line): the frame
// will be traced once the back end has started. What must not change under the tracer's start (the scene targets'
// samples: no MSAA under ray tracing) follows this, not rt_active, so it is chosen once and not again at the start.
[[nodiscard]] bool rt_will_trace() noexcept;

// A back end tells the gate when it has started and stopped (each call to start that succeeded pairs with one stop).
void note_backend_started() noexcept;
void note_backend_stopped() noexcept;
#endif

}  // namespace galaxy::render::rt
