// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The water's GPU work (render/water/water_gpu_pass.h) on the tracer's back end (rt_backend.h): its WaterGpuDevice. The
// pass's fifteen programs are shaders.tsv's `extra` rows (water_<entry>), made over the pass's own layouts; its images
// are the back end's program images, its buffers the tracer's buffers. The async plan's work goes into the async
// queue's commands (begin_async), its uploads with it; the signal submits them, and the graphics queue waits for them
// before the phase the plan names. Render thread only, between the walk's begin and end of the back end's frame
// commands.

#include "galaxy/render/gpu_types.h"
#include "galaxy/render/rt/rt_backend.h"
#include "galaxy/render/water/water_gpu_pass.h"

#include <array>
#include <cstddef>
#include <chrono>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace galaxy::render::rt {

// Upload memory for a dispatch's constant blocks (the frame's upload ring): `bytes` at `alignment`, its CPU and GPU
// addresses; a null CPU address when the ring is full.
struct RtWaterUpload {
    void* cpu = nullptr;
    gpu::Address gpu = 0u;
};
using RtWaterAllocate = std::function<RtWaterUpload(std::size_t bytes, std::size_t alignment)>;

// A frame's recording: the commands the walk began the back end on, their slot and descriptors (Backend::begin's), the
// graphics queue the async wait goes on (Direct3D 12: ID3D12CommandQueue*; Vulkan: unused, the renderer adds
// Backend::async_semaphore to its next submission), and the upload memory.
struct RtWaterFrame {
    void* commands = nullptr;
    unsigned slot = 0u;
    void* descriptors = nullptr;
    void* graphics_queue = nullptr;
    std::uint64_t index = 0u;  // the frame's number, counting up (frees wait kFramesInFlight + 1 of them)
    RtWaterAllocate allocate;
    // The renderer's graphics commands so far sent to its queue now, and the commands the frame goes on in (null: it
    // could not). Called at the graphics queue's wait for the async work (wait): what the frame recorded before the
    // wait runs beside the async submission, not behind the wait. Empty: the frame is sent whole at its end (the
    // wait holds all of it; Vulkan, whose wait the renderer's next submission carries, and Metal).
    std::function<void*()> submit_so_far;
    // The frame marked its first draw (kTimedAhead): its end is marked where the commands so far are sent.
    bool timed = false;
};

// Where a handle the device gave points: kRtWaterBuffer set, a buffer of the tracer's; clear, a program image.
inline constexpr water::WaterHandle kRtWaterBuffer = 0x80000000u;
// A water image's description as the back end's (none for a format or dimension it has no form of).
[[nodiscard]] bool rt_water_image_desc(const water::WaterImageDesc& desc, ProgramImageDesc& out) noexcept;
// A water layout's bindings as the back end's.
[[nodiscard]] std::vector<ProgramBinding> rt_water_layout(const water::WaterLayout& layout);

class RtWaterDevice final : public water::WaterGpuDevice {
public:
    explicit RtWaterDevice(Backend& backend) noexcept : backend_(backend) {}
    RtWaterDevice(const RtWaterDevice&) = delete;
    RtWaterDevice& operator=(const RtWaterDevice&) = delete;
    // Frees what is still held, at once: the caller has waited for the GPU (the tracer's stop).
    ~RtWaterDevice() override { release_all(); }

    // Every program's pipeline, before the stage's first frame (so none is made in a frame); false when one is refused
    // (a build without the water's shaders, a driver that refuses one), told by the back end.
    // With `until`, no program is begun past it but the first: programs_left() then says whether some are.
    bool make_programs(const std::chrono::steady_clock::time_point* until = nullptr);
    [[nodiscard]] bool programs_left() const noexcept { return !programs_made_; }
    // A frame's recording begins and ends: the handles freed kFramesInFlight + 1 frames ago go; an async recording still
    // open at the end (a plan with no signal) is submitted, and the frame's commands begun again.
    void begin_frame(const RtWaterFrame& frame);
    void end_frame();
    void release_all() noexcept;

    // water::WaterGpuDevice.
    [[nodiscard]] bool async_compute() const noexcept override;
    [[nodiscard]] bool separate_families() const noexcept override { return false; }  // the back end takes one family only
    [[nodiscard]] water::WaterHandle make_image(const water::WaterImageDesc& desc) override;
    [[nodiscard]] water::WaterHandle make_filled_image(const water::WaterImageDesc& desc, std::span<const std::uint8_t> texels) override;
    [[nodiscard]] water::WaterHandle make_buffer(std::uint64_t bytes, const char* name) override;
    [[nodiscard]] water::WaterHandle make_filled_buffer(std::span<const std::uint8_t> bytes, const char* name) override;
    void free(water::WaterHandle handle) noexcept override;
    [[nodiscard]] const void* view_of(water::WaterHandle image, std::uint32_t& format) override;
    bool dispatch(water::WaterQueue queue, water::WaterProgram program, const water::WaterBinds& binds,
                  std::array<std::uint32_t, 3> groups) override;
    void signal(std::uint64_t value) override;
    void wait(std::uint64_t value, water::GraphicsPhase before) override;
    void acquire(std::span<const water::WaterHandle> written) override;
    void uav_to_read(std::span<const water::WaterHandle> written, water::GraphicsPhase before) override;
    void begin_record(water::WaterQueue queue) override;

    // What the device did: dispatches recorded and refused, async submissions, uploads into the graphics queue's commands
    // this frame (async_compute() is false for such a frame: the async work would run before them), handles held.
    struct Stats {
        std::uint32_t dispatches = 0u, refused = 0u, submits = 0u, waits = 0u;
        std::uint32_t splits = 0u;  // the graphics commands sent before a wait (RtWaterFrame::submit_so_far)
        std::uint32_t graphics_uploads = 0u;
        std::uint32_t held = 0u, retiring = 0u;
        water::GraphicsPhase last_wait_before = water::GraphicsPhase::TlasBuild;
        const char* last_refusal = nullptr;  // why the last refused dispatch was (null: none this frame)
    };
    [[nodiscard]] const Stats& stats() const noexcept { return stats_; }
    // The back end's buffer of a handle (BLAS refits read the gathered vertices), kNoBuffer for an image or none.
    [[nodiscard]] std::uint32_t buffer_of(water::WaterHandle handle) const noexcept;

private:
    bool open_async();
    void close_async();
    void split(std::span<const water::WaterHandle> handles);
    bool refuse(const char* why) noexcept;
    [[nodiscard]] water::WaterHandle hold(water::WaterHandle handle);

    Backend& backend_;
    RtWaterFrame frame_{};
    bool in_frame_ = false;
    bool async_open_ = false;
    std::array<std::uint32_t, water::kWaterPrograms> programs_{};
    bool programs_made_ = false;
    bool programs_whole_ = true;          // none refused so far
    std::uint32_t programs_next_ = 0u;    // the next to make
    // A pass value signalled, and the back end's fence value it became (the waits name the pass's).
    std::vector<std::pair<std::uint64_t, std::uint64_t>> signalled_;
    std::vector<water::WaterHandle> held_;
    std::vector<std::pair<water::WaterHandle, std::uint64_t>> retiring_;  // freed, and the frame it was freed in
    std::vector<std::uint32_t> split_images_, split_buffers_;
    std::uint64_t graphics_upload_frame_ = ~0ull;
    // The graphics queue has filled or stepped the water since the async queue last did (a frame with uploads runs there): the next
    // async commands wait for it, or both would step the same rows, mip counters and ripples at once.
    bool graphics_worked_ = false;
    Stats stats_{};
};

}  // namespace galaxy::render::rt
