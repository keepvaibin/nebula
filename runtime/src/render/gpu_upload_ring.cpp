// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// UploadRing, and gpu::create_upload_memory for D3D12.
#include "galaxy/frame_timeline.h"
#include "galaxy/render/gpu_upload_ring.h"

#include "galaxy/launch_args.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>


#if !defined(NEBULA_GPU_VULKAN) && !defined(NEBULA_GPU_METAL) && !defined(NEBULA_GPU_D3D11)
#include "galaxy/windows_api.h"
#include <d3d12.h>
#endif

namespace galaxy::render {

namespace {
std::atomic<std::uint64_t> g_upload_ring_identity{1};
}  // namespace

void UploadRing::reset() noexcept {
    const gpu::UploadPlace place = place_;
    const std::size_t floor_capacity = floor_capacity_;
    const std::size_t kept_bytes = kept_bytes_;
    const bool kept_forgone = kept_forgone_;
    const std::size_t span_limit = span_limit_;
    // A buffer a worker still makes is waited for and dropped (never used by the GPU) as the future goes.
    *this = UploadRing{};
    place_ = place;
    floor_capacity_ = floor_capacity;
    kept_bytes_ = kept_bytes;
    kept_forgone_ = kept_forgone;
    span_limit_ = span_limit;
}

void UploadRing::release_into(std::vector<gpu::BufferRef>& out) {
    if (buffer_) {
        out.push_back(std::move(buffer_));
    }
    for (std::vector<Chunk>& slot : chunk_slots_) {
        for (Chunk& chunk : slot) {
            if (chunk.memory.buffer) {
                out.push_back(std::move(chunk.memory.buffer));
            }
        }
    }
    reset();
}

bool UploadRing::initialize(
    gpu::Device* device, const char* name, std::size_t bytes_per_frame,
    unsigned frames_in_flight, std::size_t capacity, bool chunks) {
    if (device == nullptr || bytes_per_frame == 0u || frames_in_flight == 0u ||
        bytes_per_frame > std::numeric_limits<std::size_t>::max() / frames_in_flight) {
        return false;
    }
    // Everything that can fail runs before the current buffer is replaced.
    const std::size_t total = std::max(bytes_per_frame * frames_in_flight, capacity);
    if (span_limit_ != 0u && total > span_limit_) {
        return false;
    }
    // The kept region takes what the span limit leaves past the segments (a whole number of pages), and asks for no more.
    if (span_limit_ != 0u && total + kept_bytes_ > span_limit_) {
        kept_bytes_ = (span_limit_ - total) & ~std::size_t{4095u};
    }
    const std::size_t kept = kept_bytes_;
    gpu::UploadMemory memory = gpu::create_upload_memory(device, total + kept, name, place_);
    if (!memory) {
        return false;
    }
    adopt(std::move(memory), device, name, bytes_per_frame, frames_in_flight, total, chunks, kept);
    return true;
}

void UploadRing::adopt(gpu::UploadMemory memory, gpu::Device* device, const char* name, std::size_t bytes_per_frame,
                       unsigned frames_in_flight, std::size_t total, bool chunks, std::size_t kept) {
    std::vector<std::uint64_t> generations(frames_in_flight, 0u);
    const gpu::Address gpu_base = memory.gpu;
    // GPU address ranges, so a DRED page-fault address can be attributed.
    std::cout << "[ring] name=" << (name != nullptr ? name : "") << " gpu=0x"
              << std::hex << gpu_base << "-0x" << (gpu_base + total + kept) << std::dec
              << " bytes=" << total << (kept != 0u ? " kept-bytes=" + std::to_string(kept) : std::string())
              << " memory=" << (memory.local ? "video (CPU-mapped)" : "host") << '\n';
    local_ = memory.local;
    writable_ = memory.writable;
    device_ = device;
    chunks_ = chunks;
    chunk_slots_.clear();
    chunk_slots_.resize(chunks ? frames_in_flight : 0u);
    chunk_bytes_made_ = 0u;
    buffer_ = std::move(memory.buffer);
    mapped_ = memory.cpu;
    gpu_base_ = gpu_base;
    name_ = name != nullptr ? name : "";
    bytes_per_frame_ = bytes_per_frame;
    frames_in_flight_ = frames_in_flight;
    capacity_ = total;
    resource_identity_ = g_upload_ring_identity.fetch_add(1, std::memory_order_relaxed);
    kept_identity_ = g_upload_ring_identity.fetch_add(1, std::memory_order_relaxed);
    kept_size_ = kept;
    kept_base_ = total;
    kept_head_ = kept_tail_ = 0u;
    kept_blocks_.clear();
    slot_generations_ = std::move(generations);
    segment_base_ = cursor_ = 0u;
    spill_cursor_ = spill_base();
    ++epoch_;
    frame_spill_ = 0u;
    high_water_ = 0u;
    requested_ = 0u;
    // The first capacity is the least the ring is ever shrunk to; a new buffer starts a new quiet window.
    if (floor_capacity_ == 0u) {
        floor_capacity_ = total;
    }
    window_peak_ = shrink_peak_ = 0u;
    window_frames_ = 0u;
    shrink_ready_ = false;
    active_slot_ = 0u;
    frame_ready_ = false;
    segment_allocation_pending_ = true;
    peak_bytes_per_frame_ = 0u;
}

void UploadRing::make_in_background(gpu::Device* device, std::size_t capacity, gpu::UploadUse use) {
    if (making_.valid() || device == nullptr || capacity == 0u) {
        return;
    }
    // Under a span limit the buffer, segments, spill and kept region together, stays within it (as grown_capacity
    // places the frame): the kept region gives way first.
    std::size_t kept = kept_bytes_;
    if (span_limit_ != 0u && capacity + kept > span_limit_) {
        kept = span_limit_ > capacity ? (span_limit_ - capacity) & ~std::size_t{4095u} : 0u;
    }
    making_capacity_ = capacity;
    making_kept_ = kept;
    making_ = std::async(std::launch::async, [device, bytes = capacity + kept, name = name_, place = place_, use] {
        return gpu::create_upload_memory(device, bytes, name, place, use);
    });
}

bool UploadRing::take_made(unsigned segments, bool chunks, bool wait, std::vector<gpu::BufferRef>& old, bool& failed) {
    if (!making_.valid() || (!wait && making_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)) {
        return false;
    }
    gpu::UploadMemory memory = making_.get();
    const std::size_t capacity = making_capacity_;
    const std::size_t kept = making_kept_;
    making_capacity_ = 0u;
    if (!memory) {
        if (capacity > capacity_) {
            failed = true;  // out of upload memory: the size it has, and no further growth
            std::cerr << "[gpu-rings] grow " << name_ << " failed\n";
        }
        return false;
    }
    if (place_ == gpu::UploadPlace::GpuWritable && writable_ && !memory.writable) {
        // A ring the GPU writes (the matrix ring: the compose pass makes its rows) never takes a buffer it cannot: taken,
        // compose_ready() would turn the pass off and no model would have its matrices. The old one stays, no growth.
        failed = true;
        std::cerr << "[gpu-rings] grow " << name_ << " failed: the new buffer takes no GPU writes\n";
        return false;
    }
    gpu::Device* const device = device_;
    const char* const name = name_;
    release_into(old);
    adopt(std::move(memory), device, name, UploadRing::budget(capacity, segments), segments, capacity, chunks, kept);
    return true;
}

bool UploadRing::resegment(std::size_t bytes_per_frame, unsigned frames_in_flight) {
    if (!buffer_ || mapped_ == nullptr || bytes_per_frame == 0u || frames_in_flight == 0u ||
        bytes_per_frame > capacity_ / frames_in_flight) {
        return false;
    }
    bytes_per_frame_ = bytes_per_frame;
    frames_in_flight_ = frames_in_flight;
    resource_identity_ = g_upload_ring_identity.fetch_add(1, std::memory_order_relaxed);
    slot_generations_.assign(frames_in_flight, 0u);
    segment_base_ = cursor_ = 0u;
    spill_cursor_ = spill_base();
    ++epoch_;
    frame_spill_ = 0u;
    active_slot_ = 0u;
    frame_ready_ = false;
    segment_allocation_pending_ = true;
    peak_bytes_per_frame_ = 0u;
    return true;
}

void UploadRing::begin_frame(unsigned frame_slot) {
    if (mapped_ == nullptr || frame_slot >= frames_in_flight_) {
        throw std::runtime_error("UploadRing frame slot is out of range");
    }
    // The frame before: what it took (segment, spill and chunks) joins the quiet window. A window of kQuietFrames frames and
    // kQuietNs whose peak stayed within a quarter of the budget lets the ring shrink (wants_shrink); a busier one does not.
    if (frame_ready_) {
        window_peak_ = std::max(window_peak_, cursor_ - segment_base_ + frame_spill_);
        const auto now_ns = [] {
            return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                  std::chrono::steady_clock::now().time_since_epoch())
                                                  .count());
        };
        if (window_frames_ == 0u) {
            window_start_ns_ = now_ns();
        }
        if (++window_frames_ >= kQuietFrames && now_ns() - window_start_ns_ >= kQuietNs) {
            shrink_ready_ = capacity_ > floor_capacity_ && window_peak_ <= bytes_per_frame_ / 4u;
            shrink_peak_ = window_peak_;
            window_peak_ = 0u;
            window_frames_ = 0u;
        } else if (window_peak_ > bytes_per_frame_ / 4u) {
            shrink_ready_ = false;  // busier since the quiet window: no shrink at the next moment
        }
    }
    active_slot_ = frame_slot;
    // The oldest kept blocks released at least frames_in_flight frames ago: the GPU is past every frame that read them.
    ++frame_count_;
    while (!kept_blocks_.empty() && kept_blocks_.front().released != std::numeric_limits<std::uint64_t>::max() &&
           kept_blocks_.front().released + frames_in_flight_ <= frame_count_) {
        kept_head_ = kept_blocks_.front().end;
        kept_blocks_.pop_front();
    }
    if (frame_slot < chunk_slots_.size()) {
        chunk_slots_[frame_slot].clear();  // that slot's last frame has retired: its chunks go
    }
    ++epoch_;
    segment_allocation_pending_ = true;
    segment_base_ = static_cast<std::size_t>(frame_slot) * bytes_per_frame_;
    cursor_       = segment_base_;
    frame_spill_ = 0u;
    frame_ready_ = true;
}

// A request past the segment and the spill: a chunk of this frame slot (the newest if it has room, else a new buffer at least
// twice the one before, and at least the request), counted into the frame's use so the ring grows at the next boundary.
UploadRing::Allocation UploadRing::allocate_in_chunk(std::size_t size, std::size_t alignment, std::size_t& wanted) {
    std::vector<Chunk>& chunks = chunk_slots_[active_slot_];
    const auto place = [&](Chunk& chunk) -> Allocation {
        const std::size_t at = chunk.used + ((std::size_t{0} - chunk.used) & (alignment - 1u));
        if (at > chunk.size || size > chunk.size - at) {
            return {};
        }
        chunk.used = at + size;
        return Allocation{chunk.memory.cpu + at, chunk.memory.gpu + static_cast<gpu::Address>(at), at, gpu::raw(chunk.memory.buffer)};
    };
    if (!chunks.empty()) {
        if (const Allocation placed = place(chunks.back()); placed.cpu != nullptr) {
            return placed;
        }
    }
    constexpr std::size_t kFirstChunk = std::size_t{4} << 20u;
    wanted = std::max({size + alignment, kFirstChunk, chunks.empty() ? std::size_t{0} : chunks.back().size * 2u});
    Chunk chunk;
    chunk.memory = gpu::create_upload_memory(device_, wanted, name_, place_);
    if (!chunk.memory) {
        return {};
    }
    chunk.size = wanted;
    chunk_bytes_made_ += wanted;
    std::cerr << "[ring] name=" << name_ << " chunk bytes=" << wanted << " (a frame took more than its segment and the spill)\n";
    chunks.push_back(std::move(chunk));
    return place(chunks.back());
}

UploadRing::Allocation UploadRing::allocate(std::size_t size, std::size_t alignment) {
    Allocation out;
    std::size_t wanted = 0u;
    switch (take(size, alignment, out, wanted)) {
    case Miss::None:
        return out;
    case Miss::NotReady:
        throw std::runtime_error("UploadRing allocation before begin_frame");
    case Miss::Alignment:
        throw std::runtime_error("UploadRing alignment is not a nonzero power of two");
    case Miss::NoChunk:
        throw std::runtime_error(std::string("UploadRing '") + name_ + "' out of upload memory for a chunk of " +
                                 std::to_string(wanted) + " B");
    case Miss::Exhausted:
        break;
    }
    throw std::runtime_error(
        std::string("UploadRing '") + name_ + "' exhausted: request " +
        std::to_string(size) + " B at frame-used " +
        std::to_string(cursor_ - segment_base_ + frame_spill_) + "/" +
        std::to_string(bytes_per_frame_) + " B and spill left " +
        std::to_string(spill_left()) + " of " + std::to_string(capacity_ - spill_base()) + " B");
}

UploadRing::Allocation UploadRing::try_allocate(std::size_t size, std::size_t alignment) noexcept {
    try {
        Allocation out;
        std::size_t wanted = 0u;
        return take(size, alignment, out, wanted) == Miss::None ? out : Allocation{};
    } catch (...) {
        return {};
    }
}

UploadRing::Kept UploadRing::keep(std::size_t size, std::size_t alignment) noexcept {
    if (mapped_ == nullptr || size == 0u || alignment == 0u || (alignment & (alignment - 1u)) != 0u) {
        return {};
    }
    // The region's size is a multiple of 4096, so a position's alignment is its offset's; no block wraps its end.
    std::uint64_t at = kept_tail_ + ((std::uint64_t{0} - kept_tail_) & (alignment - 1u));
    std::size_t offset = kept_size_ != 0u ? static_cast<std::size_t>(at % kept_size_) : 0u;
    if (kept_size_ != 0u && size <= kept_size_ && offset + size > kept_size_) {
        at += kept_size_ - offset;
        offset = 0u;
    }
    if (size > kept_size_ || at + size - kept_head_ > kept_size_) {
        if (kept_forgone_) {
            return {};
        }
        // Room for eight such blocks (a list's, held over the lists and frames in flight) with the next buffer.
        constexpr std::size_t kStep = std::size_t{1} << 20u;
        std::size_t want = (size * 8u + kStep - 1u) / kStep * kStep;
        if (span_limit_ != 0u) {
            // As much as the span limit leaves past the segments; none asked when not even this block would fit.
            const std::size_t room = span_limit_ > capacity_ ? (span_limit_ - capacity_) & ~std::size_t{4095u} : 0u;
            want = std::min(want, room);
            if (want < size) {
                return {};
            }
        }
        kept_bytes_ = std::max(kept_bytes_, want);
        return {};
    }
    kept_tail_ = at + size;
    kept_blocks_.push_back(KeptBlock{kept_tail_});
    return Kept{Allocation{mapped_ + kept_base_ + offset, gpu_base_ + static_cast<gpu::Address>(kept_base_ + offset),
                           kept_base_ + offset, nullptr},
                kept_tail_};
}

bool UploadRing::kept_fits(std::size_t size, std::size_t alignment) const noexcept {
    if (mapped_ == nullptr || size == 0u || alignment == 0u || (alignment & (alignment - 1u)) != 0u || size > kept_size_) {
        return false;
    }
    // keep()'s placement: aligned at the tail, and past the region's end to its start where the block would wrap.
    std::uint64_t at = kept_tail_ + ((std::uint64_t{0} - kept_tail_) & (alignment - 1u));
    const std::size_t offset = static_cast<std::size_t>(at % kept_size_);
    if (offset + size > kept_size_) {
        at += kept_size_ - offset;
    }
    return at + size - kept_head_ <= kept_size_;
}

void UploadRing::release_kept(std::uint64_t end) {
    // The block of that end, newest first (a list gives back its own block, most often a recent one).
    for (auto block = kept_blocks_.rbegin(); block != kept_blocks_.rend(); ++block) {
        if (block->end == end) {
            block->released = frame_count_;
            return;
        }
    }
}

UploadRing::Miss UploadRing::take(std::size_t size, std::size_t alignment, Allocation& out, std::size_t& wanted) {
    if (!frame_ready_) {
        return Miss::NotReady;
    }
    if (alignment == 0u || (alignment & (alignment - 1u)) != 0u) {
        return Miss::Alignment;
    }
    // Padding by unsigned negation cannot overflow; padding and payload are checked before any address is formed.
    const auto fits = [&](std::size_t at, std::size_t end) {
        const std::size_t padding = (std::size_t{0} - at) & (alignment - 1u);
        const std::size_t remaining = end - at;
        return padding <= remaining && size <= remaining - padding;
    };
    std::size_t aligned = 0u;
    gpu::Resource* chunk_resource = nullptr;
    Allocation chunked;
    if (fits(cursor_, segment_base_ + bytes_per_frame_)) [[likely]] {
        aligned = cursor_ + ((std::size_t{0} - cursor_) & (alignment - 1u));
        cursor_ = aligned + size;
    } else if (fits(spill_cursor_, capacity_)) {
        aligned = spill_cursor_ + ((std::size_t{0} - spill_cursor_) & (alignment - 1u));
        frame_spill_ += aligned + size - spill_cursor_;
        spill_cursor_ = aligned + size;
    } else if (chunks_ && device_ != nullptr && active_slot_ < chunk_slots_.size()) {
        chunked = allocate_in_chunk(size, alignment, wanted);
        if (chunked.cpu == nullptr) {
            return Miss::NoChunk;
        }
        chunk_resource = chunked.resource;
        frame_spill_ += size + alignment;
    } else {
        return Miss::Exhausted;
    }
    // Bytes this frame has handed out: the floor for its budget.
    const std::size_t frame_used = cursor_ - segment_base_ + frame_spill_;
    if (frame_used > peak_bytes_per_frame_) {
        peak_bytes_per_frame_ = frame_used;
        high_water_ = std::max(high_water_, frame_used);
    }
    // A slot's generation advances on its first nonzero allocation only: fence-only chunks begin the frame but
    // write no bytes.
    if (size != 0 && segment_allocation_pending_) {
        ++slot_generations_[active_slot_];
        segment_allocation_pending_ = false;
    }
    if (chunk_resource != nullptr) {
        out = chunked;
        return Miss::None;
    }
    out = Allocation{
        mapped_ + aligned,
        gpu_base_ + static_cast<gpu::Address>(aligned),
        aligned,
        nullptr
    };
    return Miss::None;
}

RingRemake upload_rings_due(std::span<const UploadRingSlot> rings, std::uint64_t frame_index, bool failed) noexcept {
    if (::galaxy::diagnosing(::galaxy::kDiagnoseRingStress) && frame_index % ::galaxy::kRingStressFrames == 0u) {
        return RingRemake::All;
    }
    // A ring whose buffer is on its worker is still taken after another ring's growth failed (by `failed` alone, the
    // worker's buffer was stranded and that ring never grew).
    const bool wanted = std::any_of(rings.begin(), rings.end(), [failed](const UploadRingSlot& slot) {
        return slot.ring->making() || (!failed && slot.ring->wants_new_size());
    });
    return wanted ? RingRemake::Wanted : RingRemake::None;
}

bool remake_upload_rings(gpu::Device* device, std::span<const UploadRingSlot> rings, bool all, bool& failed,
                         std::vector<gpu::BufferRef>& old) {
    bool made = false;
    for (const UploadRingSlot& slot : rings) {
        UploadRing& ring = *slot.ring;
        if (!all && ring.making()) {
            // The worker's buffer once made; waited for only by a frame that would not fit, and dropped when it is no larger
            // (a shrink that more bytes overtook): the ring then grows at once below.
            // A buffer whose budget would not hold the frame is dropped as well (a frame that asked more since it was
            // begun): taken, the frame would not fit it either.
            // A ring with chunks takes what fits neither its segment nor its spill in a chunk: it never waits for the
            // worker's buffer, nor makes one on this thread (in RC8b the constant ring's 4 to 32 MB was made at once in
            // play, after the tracer's first frame).
            const bool now = ring.must_grow_now() && !slot.chunks;
            if (now && (ring.making_capacity() <= ring.capacity() ||
                        UploadRing::budget(ring.making_capacity(), slot.segments) < ring.needed_bytes())) {
                ring.drop_made();
            } else {
                const std::size_t asked = ring.requested();
                const bool taken = ring.take_made(slot.segments, slot.chunks, now, old, failed);
                made |= taken;
                if (taken) {
                    ring.require_frame_bytes(asked);  // the new buffer keeps this frame's ask (initialize clears it)
                }
                if (taken || !now) {
                    continue;
                }
                // Waited for, and none could be made: the frame still has to fit, so the ring is made again at once
                // below (at the size it has, once a growth failed: the walk then misses its rows and draws no picture,
                // draw_walker.cpp, rather than the frame throwing).
            }
        }
        if (!all && !ring.wants_new_size()) {
            continue;
        }
        const std::size_t had = ring.capacity();
        std::size_t capacity = ring.wants_shrink() ? ring.shrunk_capacity(slot.segments)
                                                   : failed ? had : ring.grown_capacity(slot.segments);
        if (capacity == 0u) {
            failed = true;
            capacity = had;
        }
        if (!all && capacity == had && !ring.kept_short()) {
            continue;
        }
        const bool background = !all && !(ring.must_grow_now() && !slot.chunks);
        if (capacity != had) {
            std::cerr << "[gpu-rings] " << (capacity > had ? "grow " : "shrink ") << slot.name
                      << " frame-high-water-kb=" << (ring.high_water() >> 10u) << " asked-kb=" << (ring.requested() >> 10u)
                      << " budget-kb=" << (ring.bytes_per_frame() >> 10u) << " mb=" << (had >> 20u) << "->" << (capacity >> 20u)
                      << (background ? " (made by a worker)" : " (made now)") << '\n';
        }
        if (background) {
            ring.make_in_background(device, capacity, slot.use);
            continue;
        }
        const std::size_t asked = ring.requested();
        ring.release_into(old);
        made = true;
        galaxy::timeline::record(galaxy::timeline::Event::RingMakeBegin, 0u, capacity);
        const bool remade =
            ring.initialize(device, slot.name, UploadRing::budget(capacity, slot.segments), slot.segments, capacity, slot.chunks);
        galaxy::timeline::record(galaxy::timeline::Event::RingMakeEnd, 0u, capacity);
        if (remade) {
            ring.require_frame_bytes(asked);
            continue;
        }
        // Out of upload memory: the size it had, no kept region (its users fall back to their own uploads), and no
        // further growth.
        failed = true;
        std::cerr << "[gpu-rings] grow " << slot.name << " failed\n";
        ring.forgo_kept();
        if (!ring.initialize(device, slot.name, UploadRing::budget(had, slot.segments), slot.segments, had, slot.chunks)) {
            throw std::runtime_error("upload ring resize failed");
        }
    }
    return made;
}

}  // namespace galaxy::render

#if !defined(NEBULA_GPU_VULKAN) && !defined(NEBULA_GPU_METAL) && !defined(NEBULA_GPU_D3D11)
namespace galaxy::render::gpu {

bool device_removed(Device* device) noexcept {
    return device != nullptr && device->GetDeviceRemovedReason() != S_OK;
}

namespace {

// GPU upload heaps (OPTIONS16): video memory the CPU maps through a resizable BAR. A discrete adapter's alone: on one that
// shares the system's memory (UMA) an upload heap is already memory the GPU reads at full speed, so the BAR saves nothing.
bool gpu_upload_heaps(Device* device) {
    D3D12_FEATURE_DATA_ARCHITECTURE architecture{};
    if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE, &architecture, sizeof(architecture))) ||
        architecture.UMA == TRUE) {
        return false;
    }
    D3D12_FEATURE_DATA_D3D12_OPTIONS16 options{};
    return SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS16, &options, sizeof(options))) &&
           options.GPUUploadHeapSupported == TRUE;
}

}  // namespace

UploadMemory create_upload_memory(Device* device, std::size_t bytes, const char* name, UploadPlace place, UploadUse) {
    UploadMemory out;
    if (device == nullptr || bytes == 0u) {
        return out;
    }
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = static_cast<UINT64>(bytes);
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_UNKNOWN;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    BufferRef buffer;
    void* mapped = nullptr;
    const D3D12_RANGE no_read{0, 0};
    bool local = false;
    bool writable = false;
    if (place == UploadPlace::GpuWritable) {
        // Unordered access: in video memory the CPU maps (a GPU upload heap), else in system memory with write-combined
        // pages (a custom heap; an upload heap's buffer takes no unordered access), in the common state either way; one
        // the device refuses leaves the upload heap below, which the GPU only reads.
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        D3D12_HEAP_PROPERTIES heaps[2]{};
        heaps[0].Type = D3D12_HEAP_TYPE_GPU_UPLOAD;
        heaps[1].Type = D3D12_HEAP_TYPE_CUSTOM;
        heaps[1].CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_WRITE_COMBINE;
        heaps[1].MemoryPoolPreference = D3D12_MEMORY_POOL_L0;
        for (unsigned i = gpu_upload_heaps(device) ? 0u : 1u; i < 2u && !writable; ++i) {
            if (SUCCEEDED(device->CreateCommittedResource(&heaps[i], D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COMMON,
                                                          nullptr, IID_PPV_ARGS(&buffer))) &&
                SUCCEEDED(buffer->Map(0, &no_read, &mapped)) && mapped != nullptr) {
                writable = true;
                local = i == 0u;
                break;
            }
            buffer.Reset();
            mapped = nullptr;
        }
        if (!writable) {
            rd.Flags = D3D12_RESOURCE_FLAG_NONE;
        }
    }
    if (place == UploadPlace::GpuLocal && gpu_upload_heaps(device)) {
        // In video memory the CPU writes: created in the common state (a buffer there is promoted to the read state a draw
        // needs), else as an upload heap's buffer is; a heap that refuses either leaves the upload heap below.
        D3D12_HEAP_PROPERTIES local_hp{};
        local_hp.Type = D3D12_HEAP_TYPE_GPU_UPLOAD;
        for (const D3D12_RESOURCE_STATES state : {D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_GENERIC_READ}) {
            if (SUCCEEDED(device->CreateCommittedResource(&local_hp, D3D12_HEAP_FLAG_NONE, &rd, state, nullptr,
                                                          IID_PPV_ARGS(&buffer))) &&
                SUCCEEDED(buffer->Map(0, &no_read, &mapped)) && mapped != nullptr) {
                local = true;
                break;
            }
            buffer.Reset();
            mapped = nullptr;
        }
    }
    if (!local && !writable &&
        (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                nullptr, IID_PPV_ARGS(&buffer))) ||
         FAILED(buffer->Map(0, &no_read, &mapped)) || mapped == nullptr)) {
        return out;
    }
    if (name != nullptr) {
        buffer->SetName(std::wstring(name, name + std::strlen(name)).c_str());
    }
    out.cpu = static_cast<std::byte*>(mapped);
    out.gpu = buffer->GetGPUVirtualAddress();
    out.buffer = std::move(buffer);
    out.local = local;
    out.writable = writable;
    return out;
}

}  // namespace galaxy::render::gpu
#endif
