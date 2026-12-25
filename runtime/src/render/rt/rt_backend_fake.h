// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A stand-in for the tracer's back end (rt_backend.h), for tests of what drives it: no GPU. It keeps what was recorded
// and counts what a real back end would not forgive.

#include "galaxy/render/rt/rt_backend.h"
#include "galaxy/render/rt/rt_caps.h"
#include "galaxy/render/rt/rt_shaders.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace galaxy::render::rt::fake {

// A program's dispatch as the stand-in recorded it (Backend::dispatch_program): its row's name, its groups, whether
// it went into the async queue's commands (begun on begin_async's), and what it bound.
struct ProgramDispatch {
    std::string name;
    std::array<std::uint32_t, 3> groups{};
    bool async = false;
    ProgramBinds binds{};
};

// The same of a program from outside this build (Backend::dispatch_bytecode): its images, the first `reads` of them read.
struct CodeDispatch {
    std::string name;
    std::vector<std::uint32_t> images;
    std::uint32_t reads = 0u;
    std::array<std::uint32_t, 2> groups{};
    BufferView constants{};
};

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
    // Images filled from the CPU (Backend::make_filled_image): how many, the last one's format, size and texels.
    std::uint32_t filled_images = 0u;
    ImageFormat last_image_format = ImageFormat::Rgba8;
    std::uint32_t last_image_width = 0u, last_image_height = 0u;
    std::vector<std::uint8_t> last_image_texels;
    std::uint32_t pages = 0u;       // alive now
    // The SHaRC cache's binds (PassBinds t30, t31, u10, u11) over all passes, and the shader of the last pass.
    std::uint32_t sharc_reads = 0u, sharc_writes = 0u;
    // The levels of passes prepared together (Backend::prepare with two passes or more), and their passes.
    std::uint32_t prepares = 0u, prepared_passes = 0u;
    unsigned last_shader = ~0u;
    std::uint32_t shader_passes[static_cast<unsigned>(RtShader::Count)]{};  // the passes of each shader
    std::uint64_t shader_constants[static_cast<unsigned>(RtShader::Count)]{};  // where the frame constants of its last dispatch lie
    gpu::Address shader_pass_constants[static_cast<unsigned>(RtShader::Count)]{};  // the pass constants of each shader's last pass
    unsigned shader_groups[static_cast<unsigned>(RtShader::Count)][2]{};  // the groups of each shader's last pass
    std::uint32_t shader_cache[static_cast<unsigned>(RtShader::Count)][4]{};  // the cache's buffers of its last pass: t30, t31, u10, u11
    unsigned refuse_shader = ~0u;  // a test's: the device refuses this shader's passes
    // What must stay zero: two builds between barriers sharing scratch, a build outside its pages, a refit or a copy of
    // a structure not finished by a barrier, a structure named after it was freed, a SHaRC buffer bound for a read that
    // is not in read use (or for a write that is), one buffer bound for both in a pass, a buffer that is not there.
    std::uint32_t faults = 0u;
    // What a test sets: scratch pages are refused, as by a device whose memory is full; the device's memory budget
    // (Backend::memory_budget; 0: not known).
    bool refuse_scratch = false;
    // The same for structures: no page is given for them; or none is placed for a mesh of so many triangles (0: every one is),
    // and how many were asked for and refused.
    bool refuse_pages = false;
    std::uint32_t refuse_triangles = 0u;
    std::uint32_t refused_structures = 0u;
    std::uint64_t memory_budget = 0u;
    // Placed heaps and images (Backend::make_heap, make_placed_image), the aliasing barriers recorded, and the passes
    // that touched a placed image whose memory another image had taken since it was begun (each also a fault).
    std::uint32_t heaps = 0u, placed_images = 0u, aliases = 0u, alias_faults = 0u;
    bool refuse_heap = false;  // a test's: the device has no memory for a heap
    std::uint32_t heap_wait = 0u;  // a test's: as often heap_ready says not yet
    std::uint32_t sizes_wait = 0u;  // the same for sizes_ready
    std::uint32_t sizes_held = 0u;  // the sizes asked while it would have said so
    // The async compute queue: whether the device has one (a test's setting), its submissions, the last value waited for.
    bool async_queue = false;
    std::uint32_t async_submits = 0u;
    std::uint64_t async_wait = 0u;
    std::uint32_t async_waits = 0u;
    std::uint32_t async_follows = 0u;  // async commands that wait for the graphics queue first
    std::uint32_t sends = 0u;  // counted by a test whose renderer sends its commands in the middle of a frame: what they wrote is done for the async queue
    // The walk's own async submission (kAsyncWalk): its submissions, the passes recorded into it, and what must stay zero (each also a fault): an
    // image or a cache buffer one queue writes while the other has it (the graphics queue's work since the commands were last sent, or the
    // async queue's not waited for), and an image such a pass finds in a use of the raster's, which a compute queue's commands cannot name.
    std::uint32_t async_walks = 0u, async_passes = 0u, async_races = 0u, async_raster_uses = 0u;
    // Changes of use begun ahead (prepare), those ended by the use they were begun for, by change() alone, and by another use than foreseen.
    std::uint32_t ahead_begun = 0u, ahead_met = 0u, ahead_closed = 0u, ahead_missed = 0u;
    // A test's: the stand-in's timestamps (time_mark, the async submission's), each the count of passes and async
    // submissions so far in ticks of `tick_ms` milliseconds (0: the device has no timestamps, as before). With
    // `mark_tick`, each timestamp written also takes a tick of its own, as a GPU's write of one takes time.
    double tick_ms = 0.0;
    bool mark_tick = false;
    std::uint32_t marks_written = 0u;
    const void* commands = nullptr;  // the commands the last begin named
    // Programs of their own layout: made, and refused (a layout program_layout_fault refuses, or every one while
    // `refuse_programs`: a build without their shaders); their dispatches in order, and those refused (program_check);
    // their images alive and those filled (the last one's texels); program_reads calls.
    bool refuse_programs = false;
    std::uint32_t programs = 0u, program_refusals = 0u, dispatch_refusals = 0u;
    std::vector<ProgramDispatch> program_dispatches;
    std::uint32_t program_images = 0u, filled_program_images = 0u, program_reads = 0u;
    // Programs from outside this build: made, every one refused while a test says so, and their dispatches in order.
    bool refuse_codes = false;
    std::uint32_t codes = 0u;
    std::vector<CodeDispatch> code_dispatches;
    std::uint32_t async_fills = 0u;  // buffers and images filled into the async queue's commands (of all filled)
    std::string last_dispatch_refusal;  // the last refused program dispatch: its row, binding and why
    std::vector<std::uint8_t> last_program_texels;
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
