// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A stand-in for the tracer's back end (rt_backend.h), for tests of what drives it: no GPU. It keeps what was recorded
// and counts what a real back end would not forgive.

#include "galaxy/render/rt/rt_caps.h"
#include "galaxy/render/rt/rt_shaders.h"

#include <cstdint>
#include <vector>

namespace galaxy::render::rt::fake {

struct Log {
    std::uint32_t builds = 0u, refits = 0u, barriers = 0u, compactions = 0u, asks = 0u;
    std::uint32_t scenes = 0u;           // top-level builds
    std::uint32_t images = 0u, passes = 0u, buffers = 0u;
    std::uint32_t scene_instances = 0u;  // of the last one
    std::uint32_t structures = 0u;  // alive now
    std::uint32_t micromaps = 0u, micromap_builds = 0u;  // alive now; built
    // Buffers filled from the CPU (Backend::make_filled_buffer), their bytes, and the last one's contents; buffers freed.
    std::uint32_t filled_buffers = 0u, freed_buffers = 0u;
    std::uint64_t filled_bytes = 0u;
    std::vector<std::uint8_t> last_filled;
    std::uint32_t pages = 0u;       // alive now
    // The SHaRC cache's binds (PassBinds t30, t31, u10, u11) over all passes, and the shader of the last pass.
    std::uint32_t sharc_reads = 0u, sharc_writes = 0u;
    // The levels of passes prepared together (Backend::prepare with two passes or more), and their passes.
    std::uint32_t prepares = 0u, prepared_passes = 0u;
    unsigned last_shader = ~0u;
    std::uint32_t shader_passes[static_cast<unsigned>(RtShader::Count)]{};  // the passes of each shader
    // What must stay zero: two builds between barriers sharing scratch, a build outside its pages, a refit or a copy of
    // a structure not finished by a barrier, a structure named after it was freed, a SHaRC buffer bound for a read that
    // is not in read use (or for a write that is), one buffer bound for both in a pass, a buffer that is not there.
    std::uint32_t faults = 0u;
    // What a test sets: scratch pages are refused, as by a device whose memory is full; the device's memory budget
    // (Backend::memory_budget; 0: not known).
    bool refuse_scratch = false;
    std::uint64_t memory_budget = 0u;
};

// The record and the setting a started back end needs (rt_active.h), for a scope: the device reports everything the tracer
// needs and the setting is on; what was there before comes back at the end.
class ScopedRtOn {
public:
    ScopedRtOn();
    ~ScopedRtOn();
    ScopedRtOn(const ScopedRtOn&) = delete;
    ScopedRtOn& operator=(const ScopedRtOn&) = delete;

private:
    RtCaps caps_;
    bool wanted_ = false;
};

// The log since the last reset (the back end's start resets it too).
[[nodiscard]] Log& log() noexcept;
void reset_log() noexcept;
// The stand-in's sizes for `triangles`: a structure, a build's scratch, a refit's scratch, and the compacted size it
// answers for a structure in a range of `bytes`.
[[nodiscard]] std::uint64_t structure_bytes(std::uint32_t triangles) noexcept;
[[nodiscard]] std::uint64_t compacted_bytes(std::uint64_t bytes) noexcept;
[[nodiscard]] std::uint64_t scene_bytes(std::uint32_t instances) noexcept;

}  // namespace galaxy::render::rt::fake
