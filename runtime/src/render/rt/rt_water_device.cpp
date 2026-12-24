// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/rt/rt_water_device.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace galaxy::render::rt {

namespace {

[[nodiscard]] ProgramDim dim_of(water::WaterDim dim) noexcept {
    switch (dim) {
    case water::WaterDim::Tex2D: return ProgramDim::Tex2D;
    case water::WaterDim::Tex2DArray: return ProgramDim::Tex2DArray;
    case water::WaterDim::Tex3D: return ProgramDim::Tex3D;
    case water::WaterDim::Cube: return ProgramDim::Cube;
    case water::WaterDim::None: break;
    }
    return ProgramDim::None;
}

[[nodiscard]] ImageFormat format_of(water::WaterFormat format) noexcept {
    switch (format) {
    case water::WaterFormat::Rgba16f: return ImageFormat::Rgba16f;
    case water::WaterFormat::Rg16f: return ImageFormat::Rg16f;
    case water::WaterFormat::Rg32f: return ImageFormat::Rg32f;
    case water::WaterFormat::R32ui: return ImageFormat::R32ui;
    case water::WaterFormat::Rgba32f: return ImageFormat::Rgba32f;
    case water::WaterFormat::R16ui: return ImageFormat::R16ui;
    }
    return ImageFormat::Rgba16f;
}

[[nodiscard]] ProgramBind bind_of(water::WaterBind kind) noexcept {
    switch (kind) {
    case water::WaterBind::Constants: return ProgramBind::Constants;
    case water::WaterBind::Texture: return ProgramBind::Texture;
    case water::WaterBind::Buffer: return ProgramBind::Buffer;
    case water::WaterBind::RwTexture: return ProgramBind::RwTexture;
    case water::WaterBind::RwBuffer: return ProgramBind::RwBuffer;
    case water::WaterBind::Sampler: return ProgramBind::Sampler;
    }
    return ProgramBind::Texture;
}

[[nodiscard]] ProgramSampler sampler_of(water::WaterSampler sampler) noexcept {
    switch (sampler) {
    case water::WaterSampler::Clamp: return ProgramSampler::Clamp;
    case water::WaterSampler::Wrap: return ProgramSampler::Wrap;
    case water::WaterSampler::None: break;
    }
    return ProgramSampler::None;
}

// A constant block's bytes in the frame's upload memory, 256-byte aligned (a CBV's and a uniform buffer offset's
// alignment on every device the tracer runs on).
constexpr std::size_t kConstantAlign = 256u;

}  // namespace

bool rt_water_image_desc(const water::WaterImageDesc& desc, ProgramImageDesc& out) noexcept {
    out = ProgramImageDesc{format_of(desc.format), dim_of(desc.dim), desc.width, desc.height, 1u, 1u, desc.mips};
    if (out.dim == ProgramDim::Tex2DArray) {
        out.layers = desc.layers;
    } else if (out.dim == ProgramDim::Cube) {
        out.layers = 6u;
    } else if (out.dim == ProgramDim::Tex3D) {
        out.depth = desc.depth;
    }
    return program_image_fault(out).empty();
}

std::vector<ProgramBinding> rt_water_layout(const water::WaterLayout& layout) {
    std::vector<ProgramBinding> out;
    out.reserve(layout.bindings.size());
    for (const water::WaterBinding& b : layout.bindings) {
        out.push_back(ProgramBinding{bind_of(b.kind), b.reg, b.space, b.count, dim_of(b.dim), sampler_of(b.sampler), b.stride});
    }
    return out;
}

bool RtWaterDevice::make_programs(const std::chrono::steady_clock::time_point* until) {
    if (programs_made_) {
        return true;
    }
    for (bool any = false; programs_next_ < water::kWaterPrograms; any = true) {
        if (any && until != nullptr && std::chrono::steady_clock::now() >= *until) {
            return programs_whole_;
        }
        const std::uint32_t p = programs_next_++;
        const auto program = static_cast<water::WaterProgram>(p);
        const std::vector<ProgramBinding> layout = rt_water_layout(water::water_layout_of(program));
        programs_[p] = backend_.make_program(water::water_program(program).table_name, layout);
        programs_whole_ = programs_whole_ && programs_[p] != kNoProgram;
    }
    programs_made_ = true;
    return programs_whole_;
}

void RtWaterDevice::begin_frame(const RtWaterFrame& frame) {
    frame_ = frame;
    in_frame_ = true;
    signalled_.clear();
    // What was freed long enough ago that no frame in flight can read it.
    std::erase_if(retiring_, [&](const std::pair<water::WaterHandle, std::uint64_t>& r) {
        if (frame_.index < r.second + kFramesToRelease) {
            return false;
        }
        if ((r.first & kRtWaterBuffer) != 0u) {
            backend_.free_buffer(r.first & ~kRtWaterBuffer);
        } else {
            backend_.free_program_image(r.first);
        }
        return true;
    });
    stats_.dispatches = stats_.refused = stats_.submits = stats_.waits = stats_.graphics_uploads = 0u;
    stats_.last_refusal = nullptr;
    stats_.retiring = static_cast<std::uint32_t>(retiring_.size());
}

void RtWaterDevice::end_frame() {
    if (async_open_) {
        close_async();
    }
    in_frame_ = false;
}

void RtWaterDevice::release_all() noexcept {
    for (const water::WaterHandle h : held_) {
        retiring_.emplace_back(h, 0u);
    }
    held_.clear();
    for (const std::pair<water::WaterHandle, std::uint64_t>& r : retiring_) {
        if ((r.first & kRtWaterBuffer) != 0u) {
            backend_.free_buffer(r.first & ~kRtWaterBuffer);
        } else {
            backend_.free_program_image(r.first);
        }
    }
    retiring_.clear();
    stats_.held = stats_.retiring = 0u;
}

bool RtWaterDevice::async_compute() const noexcept {
    // A frame that uploaded into the graphics queue's commands keeps its water there too: the async queue's submission
    // runs before those commands do.
    return backend_.async_compute() && graphics_upload_frame_ != frame_.index;
}

water::WaterHandle RtWaterDevice::hold(water::WaterHandle handle) {
    held_.push_back(handle);
    stats_.held = static_cast<std::uint32_t>(held_.size());
    return handle;
}

water::WaterHandle RtWaterDevice::make_image(const water::WaterImageDesc& desc) {
    ProgramImageDesc d;
    if (!rt_water_image_desc(desc, d)) {
        return water::kNoWaterHandle;
    }
    const std::uint32_t image = backend_.make_program_image(d, desc.name);
    return image == kNoImage || (image & kRtWaterBuffer) != 0u ? water::kNoWaterHandle : hold(image);
}

water::WaterHandle RtWaterDevice::make_filled_image(const water::WaterImageDesc& desc, std::span<const std::uint8_t> texels) {
    ProgramImageDesc d;
    if (!in_frame_ || !rt_water_image_desc(desc, d)) {
        return water::kNoWaterHandle;
    }
    if (!async_open_) {
        graphics_upload_frame_ = frame_.index;
        graphics_worked_ = true;
        ++stats_.graphics_uploads;
    }
    const std::uint32_t image = backend_.make_filled_program_image(d, texels, desc.name);
    return image == kNoImage || (image & kRtWaterBuffer) != 0u ? water::kNoWaterHandle : hold(image);
}

water::WaterHandle RtWaterDevice::make_buffer(std::uint64_t bytes, const char* name) {
    const std::uint32_t buffer = backend_.make_buffer(bytes, name);
    return buffer == kNoBuffer || (buffer & kRtWaterBuffer) != 0u ? water::kNoWaterHandle : hold(buffer | kRtWaterBuffer);
}

water::WaterHandle RtWaterDevice::make_filled_buffer(std::span<const std::uint8_t> bytes, const char* name) {
    if (!in_frame_) {
        return water::kNoWaterHandle;
    }
    if (!async_open_) {
        graphics_upload_frame_ = frame_.index;
        graphics_worked_ = true;
        ++stats_.graphics_uploads;
    }
    const std::uint32_t buffer = backend_.make_filled_buffer(bytes, name);
    return buffer == kNoBuffer || (buffer & kRtWaterBuffer) != 0u ? water::kNoWaterHandle : hold(buffer | kRtWaterBuffer);
}

void RtWaterDevice::free(water::WaterHandle handle) noexcept {
    const auto at = std::find(held_.begin(), held_.end(), handle);
    if (handle == water::kNoWaterHandle || at == held_.end()) {
        return;
    }
    held_.erase(at);
    retiring_.emplace_back(handle, frame_.index);
    stats_.held = static_cast<std::uint32_t>(held_.size());
    stats_.retiring = static_cast<std::uint32_t>(retiring_.size());
}

const void* RtWaterDevice::view_of(water::WaterHandle image, std::uint32_t& format) {
    format = 0u;
    if (image == water::kNoWaterHandle || (image & kRtWaterBuffer) != 0u || !in_frame_) {
        return nullptr;
    }
    const TextureView view = backend_.program_image_to_read(image);
    format = view.format;
    return view.texture;
}

std::uint32_t RtWaterDevice::buffer_of(water::WaterHandle handle) const noexcept {
    return handle != water::kNoWaterHandle && (handle & kRtWaterBuffer) != 0u ? handle & ~kRtWaterBuffer : kNoBuffer;
}

bool RtWaterDevice::open_async() {
    if (async_open_) {
        return true;
    }
    void* const commands = backend_.begin_async(frame_.slot);
    if (commands == nullptr) {
        return false;
    }
    backend_.end();
    backend_.begin(commands, frame_.slot, frame_.descriptors);
    async_open_ = true;
    if (graphics_worked_) {
        backend_.async_follows(frame_.graphics_queue);
        graphics_worked_ = false;
    }
    return true;
}

void RtWaterDevice::close_async() {
    backend_.end();
    const std::uint64_t value = backend_.end_async();
    backend_.begin(frame_.commands, frame_.slot, frame_.descriptors);
    async_open_ = false;
    if (value != 0u) {
        ++stats_.submits;
    }
    if (!signalled_.empty() && signalled_.back().second == 0u) {
        signalled_.back().second = value;
    }
}

void RtWaterDevice::begin_record(water::WaterQueue queue) {
    if (in_frame_ && queue == water::WaterQueue::AsyncCompute) {
        (void)open_async();
    }
}

bool RtWaterDevice::dispatch(water::WaterQueue queue, water::WaterProgram program, const water::WaterBinds& binds,
                             std::array<std::uint32_t, 3> groups) {
    const auto p = static_cast<std::uint32_t>(program);
    if (!in_frame_ || p >= water::kWaterPrograms) {
        return refuse("outside a frame, or no such program");
    }
    if ((!programs_made_ && !make_programs()) || programs_[p] == kNoProgram) {
        return refuse("the program was not made (no shader in this build, or the driver refused it)");
    }
    // The queue the plan named: async work in the async queue's commands; graphics work never while they are open.
    if (queue == water::WaterQueue::AsyncCompute ? !open_async() : async_open_) {
        return refuse(queue == water::WaterQueue::AsyncCompute ? "no async queue" : "graphics work while the async commands are open");
    }
    ProgramBinds out;
    for (std::size_t i = 0; i < out.refs.size() && i < binds.refs.size(); ++i) {
        const water::WaterRef& r = binds.refs[i];
        ProgramRef& to = out.refs[i];
        // An input the stage has none of (a body without a depth field, the falls of a stage without falls): unbound, so
        // it reads zero (a null view, an empty buffer), as the pass's shaders expect of it.
        if ((r.kind == water::WaterRef::Kind::Image || r.kind == water::WaterRef::Kind::Buffer) && r.handle == water::kNoWaterHandle) {
            continue;
        }
        switch (r.kind) {
        case water::WaterRef::Kind::Image:
            if ((r.handle & kRtWaterBuffer) != 0u) {
                return refuse("a buffer where the binding takes an image");
            }
            to = ProgramRef{ProgramRef::Kind::Image, r.handle, r.mip,
                            r.layer == water::WaterRef::kAllLayers ? ProgramRef::kAllLayers : r.layer, TextureView{}};
            break;
        case water::WaterRef::Kind::Buffer:
            if ((r.handle & kRtWaterBuffer) == 0u) {
                return refuse("an image where the binding takes a buffer");
            }
            to = ProgramRef{ProgramRef::Kind::Buffer, r.handle & ~kRtWaterBuffer, 0u, ProgramRef::kAllLayers, TextureView{}};
            break;
        case water::WaterRef::Kind::External:
            to = ProgramRef{ProgramRef::Kind::View, kNoImage, 0u, ProgramRef::kAllLayers,
                            TextureView{const_cast<void*>(r.external), r.external_format}};
            break;
        case water::WaterRef::Kind::None: break;
        }
    }
    for (std::size_t c = 0; c < binds.constants.size(); ++c) {
        const std::vector<std::uint8_t>& block = binds.constants[c];
        if (block.empty()) {
            continue;
        }
        const RtWaterUpload at = frame_.allocate ? frame_.allocate(block.size(), kConstantAlign) : RtWaterUpload{};
        if (at.cpu == nullptr || at.gpu == 0u) {
            return refuse("the frame's upload memory is full");
        }
        std::memcpy(at.cpu, block.data(), block.size());
        out.constants[c] = BufferView{at.gpu, block.size()};
    }
    graphics_worked_ = graphics_worked_ || !async_open_;
    if (!backend_.dispatch_program(programs_[p], out, groups[0], groups[1], groups[2])) {
        return refuse("the back end refused it (rt_program.cpp program_check)");
    }
    ++stats_.dispatches;
    return true;
}

bool RtWaterDevice::refuse(const char* why) noexcept {
    ++stats_.refused;
    stats_.last_refusal = why;
    return false;
}

void RtWaterDevice::signal(std::uint64_t value) {
    signalled_.emplace_back(value, 0u);
    if (async_open_) {
        close_async();
    }
}

void RtWaterDevice::wait(std::uint64_t value, water::GraphicsPhase before) {
    const auto at = std::find_if(signalled_.begin(), signalled_.end(), [&](const auto& s) { return s.first == value; });
    if (at == signalled_.end() || at->second == 0u) {
        return;  // nothing submitted under that value: nothing to wait for
    }
    // The graphics commands recorded so far go to the queue before the wait: they run beside the async work, and only
    // what follows waits for it. The frame goes on in the renderer's next commands.
    const bool cut = frame_.submit_so_far && frame_.graphics_queue != nullptr && !async_open_;
    if (cut) {
        if (frame_.timed) {
            backend_.time_mark(kTimedAhead, true);
        }
        if (void* const next = frame_.submit_so_far(); next != nullptr) {
            backend_.end();
            frame_.commands = next;
            backend_.begin(frame_.commands, frame_.slot, frame_.descriptors);
            ++stats_.splits;
        }
    }
    backend_.wait_async(frame_.graphics_queue, at->second);
    if (cut && frame_.timed) {
        backend_.time_mark(kTimedTracer, false);
    }
    ++stats_.waits;
    stats_.last_wait_before = before;
}

void RtWaterDevice::split(std::span<const water::WaterHandle> handles) {
    split_images_.clear();
    split_buffers_.clear();
    for (const water::WaterHandle h : handles) {
        if (h == water::kNoWaterHandle) {
            continue;
        }
        if ((h & kRtWaterBuffer) != 0u) {
            split_buffers_.push_back(h & ~kRtWaterBuffer);
        } else {
            split_images_.push_back(h);
        }
    }
}

void RtWaterDevice::acquire(std::span<const water::WaterHandle> written) {
    // One queue family: no ownership to take, only what the async work wrote made readable to the graphics work after
    // the wait (the wait itself orders it on the queue).
    if (async_open_) {
        close_async();
    }
    split(written);
    backend_.program_reads(split_images_, split_buffers_);
}

void RtWaterDevice::uav_to_read(std::span<const water::WaterHandle> written, water::GraphicsPhase) {
    split(written);
    backend_.program_reads(split_images_, split_buffers_);
}

}  // namespace galaxy::render::rt
