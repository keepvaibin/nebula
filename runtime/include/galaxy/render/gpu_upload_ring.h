// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The per-frame upload rings both renderers allocate draw data from (vertices, indices, constants, matrix
// palettes), over upload memory from gpu::create_upload_memory.

#include "galaxy/render/gpu_types.h"

#include <algorithm>
#include <limits>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <future>
#include <span>
#include <vector>

namespace galaxy::render {

// Linear per-frame allocator over one persistently mapped upload buffer, split into one segment per frame in
// flight so a frame never overwrites data the GPU still reads for an earlier one.
class UploadRing {
public:
    // Releases the buffer; the caller has retired every GPU reference to it. The place stays.
    void reset() noexcept;
    // Where the ring's memory lies from the next initialize on (and its chunks): kept across reset and release_into.
    void set_place(gpu::UploadPlace place) noexcept { place_ = place; }
    // The ring's buffer is in video memory (a GpuLocal ring on a device that offered it).
    [[nodiscard]] bool local() const noexcept { return local_; }
    // The GPU may write the ring's buffer (a GpuWritable ring whose memory the device made so).
    [[nodiscard]] bool writable() const noexcept { return writable_; }
    struct Allocation {
        std::byte* cpu = nullptr;
        gpu::Address gpu = 0;
        std::size_t offset = 0;     // within `resource`, else the whole resource
        // The chunk it lies in (a ring made with `chunks`, when the segments and the spill were full), else null: the ring's
        // own buffer. A user that names a buffer and an offset takes both from here (resource_of).
        gpu::Resource* resource = nullptr;
    };
    [[nodiscard]] gpu::Resource* resource_of(const Allocation& at) const { return at.resource != nullptr ? at.resource : resource(); }

    // `capacity`: bytes reserved beyond bytes_per_frame * frames_in_flight, so later
    // resegment() calls up to it need no new buffer. `chunks`: a request that fits neither the frame's segment nor the spill
    // is placed in a chunk of its own (a new buffer, kept until that frame's slot comes round again) instead of throwing;
    // only for a ring whose users take absolute addresses (not the matrix ring, whose rows are indexed from gpu_base()).
    bool initialize(
        gpu::Device* device,
        const char* name,
        std::size_t bytes_per_frame,
        unsigned frames_in_flight,
        std::size_t capacity = 0,
        bool chunks = false);
    // The buffer and the chunks go to `out` for the caller to release once the GPU is past every frame that used them (the
    // ring is empty after; initialize makes the next).
    void release_into(std::vector<gpu::BufferRef>& out);
    // The bytes of chunks made since initialize (diagnostics).
    [[nodiscard]] std::size_t chunk_bytes_made() const { return chunk_bytes_made_; }
    // The bytes of chunks that exist now (the frame slots' that have not begun again), for the video memory breakdown.
    [[nodiscard]] std::size_t live_chunk_bytes() const {
        std::size_t bytes = 0u;
        for (const std::vector<Chunk>& slot : chunk_slots_) {
            for (const Chunk& chunk : slot) {
                bytes += chunk.size;
            }
        }
        return bytes;
    }
    // A new segmentation inside the existing buffer (the caller has retired every GPU
    // reference to its contents); false when it does not fit.
    bool resegment(std::size_t bytes_per_frame, unsigned frames_in_flight);
    void begin_frame(unsigned frame_slot);
    // Called before the frame starts: a new list can be larger than every
    // previous frame, so growth cannot depend only on yesterday's high water.
    void require_frame_bytes(std::size_t bytes) noexcept {
        requested_ = std::max(requested_, bytes);
        window_peak_ = std::max(window_peak_, bytes);
    }

    // Bump-allocates in the current frame's segment, then in the spill region behind the segments (the capacity
    // past them), which only a resegment or initialize rewinds: spilled() asks the caller to grow the ring at the
    // next frame boundary. `alignment` must be a nonzero power of two. Exhausting both goes to a chunk (a ring made with
    // `chunks`), else throws rather than dropping geometry. A rejected request consumes nothing.
    Allocation allocate(std::size_t size, std::size_t alignment);
    // allocate's placement without its throws: an empty Allocation (cpu null) where allocate would throw, consuming nothing.
    [[nodiscard]] Allocation try_allocate(std::size_t size, std::size_t alignment) noexcept;

    // The peak since the last call (diagnostics windows).
    [[nodiscard]] std::size_t take_peak_bytes_per_frame() noexcept {
        const std::size_t peak = peak_bytes_per_frame_;
        peak_bytes_per_frame_ = 0u;
        return peak;
    }
    // A segmentation's per-frame budget: `capacity` in `segments` equal shares and one more share of spill, so a
    // frame may take twice its budget.
    [[nodiscard]] static std::size_t budget(std::size_t capacity, unsigned segments) {
        return capacity / (segments + 1u) & ~std::size_t{0xFFFFu};
    }
    // Grow to grown_capacity() for a frame over half the budget (its bytes asked for before it begins, require_frame_bytes,
    // or taken). The new buffer is made on a worker (make_in_background) while this one serves, and taken at a frame
    // boundary (take_made): made on the render thread, a buffer of 8 MB took 4 to 6 ms, and the picture of that frame
    // missed its refresh (R-009: the constant ring's 4 to 8 MB at a stage's fade, on every renderer). Made at once only
    // for a frame whose bytes would fit neither its segment nor the spill left (must_grow_now), in a ring without chunks:
    // one with chunks puts them in a chunk until the worker's buffer is taken (remake_upload_rings).
    [[nodiscard]] bool wants_growth() const {
        const std::size_t needed = std::max(high_water_, requested_);
        return mapped_ != nullptr && needed > bytes_per_frame_ / 2u;
    }
    // The next frame's bytes may fit neither its segment nor the spill left: the ring is made again before it. Each is
    // one block (take() places a request whole in one or the other), so they are never added: by their sum, a frame
    // that had spilled 198 KB left 64 KB of spill, the next asked 198 KB again while the larger buffer was still on its
    // worker, and 192 KB of segment and 64 KB of spill "held" it (TO-PEER 27/32: the 'matrix' ring exhausted).
    [[nodiscard]] bool must_grow_now() const {
        const std::size_t needed = needed_bytes();
        return mapped_ != nullptr && needed > bytes_per_frame_ && needed > capacity_ - std::min(capacity_, spill_cursor_);
    }
    // The bytes the ring must hold for one frame: the most taken (high_water) or asked before a frame (requested).
    [[nodiscard]] std::size_t needed_bytes() const noexcept { return std::max(high_water_, requested_); }
    // The spill left: the bytes from the spill's cursor to the capacity (one block).
    [[nodiscard]] std::size_t spill_left() const noexcept { return capacity_ - std::min(capacity_, spill_cursor_); }
    // A buffer of `capacity` bytes for this ring made on a worker thread (gpu::create_upload_memory, `use`); take_made
    // takes it. The ring is not made again while one is made.
    void make_in_background(gpu::Device* device, std::size_t capacity, gpu::UploadUse use);
    [[nodiscard]] bool making() const noexcept { return making_.valid(); }
    [[nodiscard]] std::size_t making_capacity() const noexcept { return making_capacity_; }
    // The worker's buffer, when it is made (at once with `wait`): the old buffer and chunks go to `old` and the ring is
    // made on the new one, its budget for `segments`. Empty: none was ready; `failed` set: none could be made.
    [[nodiscard]] bool take_made(unsigned segments, bool chunks, bool wait, std::vector<gpu::BufferRef>& old, bool& failed);
    // The worker's buffer waited for and dropped (never used by the GPU).
    void drop_made() noexcept {
        if (making_.valid()) {
            making_.wait();
            making_ = {};
        }
        making_capacity_ = 0u;
    }
    // The most bytes asked of one frame before it began (require_frame_bytes), since initialize.
    [[nodiscard]] std::size_t requested() const noexcept { return requested_; }
    // The capacity whose budget for `segments` is twice the high-water mark: the current one when it suffices, 0
    // when the host address space cannot represent the allocation.
    // Under a span limit (set_span_limit) the capacity stops where it and the kept region fill the limit; where that would
    // not hold the frame, at the limit itself (the frame first: initialize gives the kept region what is left). Never below
    // the current one.
    [[nodiscard]] std::size_t grown_capacity(unsigned segments) const {
        const std::size_t needed = std::max(high_water_, requested_);
        if (needed > std::numeric_limits<std::size_t>::max() / 2u || capacity_ == 0u) { return 0u; }
        std::size_t capacity = capacity_;
        while (budget(capacity, segments) < needed * 2u) {
            if (capacity > std::numeric_limits<std::size_t>::max() / 2u) {
                return 0u;
            }
            capacity *= 2u;
        }
        if (span_limit_ != 0u) {
            std::size_t room = span_limit_ > kept_bytes_ ? (span_limit_ - kept_bytes_) & ~std::size_t{0xFFFFu} : 0u;
            if (budget(room, segments) < needed) {
                room = span_limit_ & ~std::size_t{0xFFFFu};
            }
            capacity = std::min(capacity, std::max(room, capacity_));
        }
        return capacity;
    }
    // The most bytes the ring's buffer may hold, segments, spill and kept region together (0: no limit). A backend that binds
    // the whole buffer past an offset sets it to the device's largest binding: Vulkan's maxStorageBufferRange, 128 MB on
    // phones' GPUs, where a binding past it reads zeros (12-08: draw/2402-draw-args on the tablet, whose 20,000 rectangles
    // grew the matrix ring to 288 MB, drew a black frame). Kept across reset().
    void set_span_limit(std::size_t bytes) noexcept { span_limit_ = bytes; }
    [[nodiscard]] std::size_t span_limit() const noexcept { return span_limit_; }
    // After a quiet window, kQuietFrames frames in a row and kQuietNs of time, in which no frame used more than a quarter of the
    // budget (and none was asked to), the ring can give memory back: shrunk_capacity() is the smallest capacity, a halving of
    // this one at a time and never under the capacity the ring first had, whose budget is still twice the quiet window's peak.
    // The caller makes the ring again at that size at a frame boundary, as for growth. The window starts over with every
    // initialize. Frames alone are no measure: a loading screen draws thousands a second, so a stage change would shrink the
    // rings and the next stage's first frames make them again.
    // A shrink waits for a frame without the 3D scene (set_shrink_moment: a load's, a fade's), where making the ring again
    // shows nothing; a frame over a quarter of the budget before then calls it off.
    static constexpr unsigned kQuietFrames = 600u;
    static constexpr std::uint64_t kQuietNs = 30'000'000'000ull;
    [[nodiscard]] bool wants_shrink() const { return mapped_ != nullptr && shrink_ready_ && shrink_moment_ && !wants_growth(); }
    // Whether the frame about to begin may shrink the ring (it draws no 3D scene). Set before each frame boundary.
    void set_shrink_moment(bool moment) noexcept { shrink_moment_ = moment; }
    // A new size is wanted, or a buffer for one is being made, at the next frame boundary (remake_upload_rings).
    [[nodiscard]] bool wants_new_size() const { return making() || wants_growth() || wants_shrink() || kept_short(); }
    [[nodiscard]] std::size_t shrunk_capacity(unsigned segments) const {
        std::size_t capacity = capacity_;
        while (capacity / 2u >= floor_capacity_ && budget(capacity / 2u, segments) >= shrink_peak_ * 2u &&
               budget(capacity / 2u, segments) != 0u) {
            capacity /= 2u;
        }
        return capacity;
    }
    // A frame took spill bytes since the last segmentation.
    [[nodiscard]] bool spilled() const { return spill_cursor_ != spill_base(); }
    // The most bytes one frame took, segment and spill, since initialize.
    [[nodiscard]] std::size_t high_water() const { return high_water_; }
    [[nodiscard]] std::size_t bytes_per_frame() const { return bytes_per_frame_; }
    [[nodiscard]] std::size_t capacity() const { return capacity_; }
    // The addressable bytes from gpu_base(): segments and spill.
    [[nodiscard]] std::size_t total_bytes() const { return capacity_; }
    [[nodiscard]] std::size_t cursor() const { return cursor_; }
    // Counts the rewinds (begin_frame, resegment, initialize): memory allocated before the latest one may be reused
    // once its frame retires, so a user that keeps allocations together (the matrix arena's rows and their table)
    // starts over when it changes.
    [[nodiscard]] std::uint64_t epoch() const { return epoch_; }

    // The kept region: memory past the segments and the spill that a caller keeps over many frames (a frame list's
    // compose inputs, read by every picture of the list), in the ring's buffer so a pass that binds the ring reads it.
    // Blocks are placed first in, first out and given back in that order: release_kept marks one (by its end) released
    // in this frame, and the region's oldest blocks return once each is released and the GPU is past that frame
    // (frames_in_flight frames later); a block released early waits for those before it. A block that does not fit asks for a region at least
    // eight times its size, made with the ring's next buffer (wants_new_size); until then keep() returns none. A new
    // buffer empties the region and gives it a new kept_identity(), so its users place their blocks again.
    struct Kept {
        Allocation at;          // cpu null: no room
        std::uint64_t end = 0;  // the position release_kept takes
    };
    [[nodiscard]] Kept keep(std::size_t size, std::size_t alignment) noexcept;
    // keep(size, alignment) would place the block now (it takes nothing).
    [[nodiscard]] bool kept_fits(std::size_t size, std::size_t alignment) const noexcept;
    void release_kept(std::uint64_t end);
    [[nodiscard]] std::uint64_t kept_identity() const noexcept { return kept_identity_; }
    [[nodiscard]] bool kept_short() const noexcept { return kept_bytes_ > kept_size_; }
    // No kept region from the next buffer on (one the device could not make): keep() then always returns none.
    void forgo_kept() noexcept {
        kept_bytes_ = 0u;
        kept_forgone_ = true;
    }

    [[nodiscard]] gpu::Resource* resource() const { return gpu::raw(buffer_); }
    [[nodiscard]] gpu::Address gpu_base() const { return gpu_base_; }
    [[nodiscard]] const std::byte* cpu_base() const { return mapped_; }
    // The persistent mapping (the whole resource, all segments).
    [[nodiscard]] std::byte* mapped() const { return mapped_; }

private:
    [[nodiscard]] std::size_t spill_base() const { return bytes_per_frame_ * frames_in_flight_; }
    // The ring on `memory` (`total` bytes), as initialize makes it.
    void adopt(gpu::UploadMemory memory, gpu::Device* device, const char* name, std::size_t bytes_per_frame,
               unsigned frames_in_flight, std::size_t total, bool chunks, std::size_t kept);

    struct Chunk {
        gpu::UploadMemory memory;
        std::size_t size = 0;
        std::size_t used = 0;
    };
    // Empty when no chunk could be made (`wanted`: the bytes asked of the device).
    [[nodiscard]] Allocation allocate_in_chunk(std::size_t size, std::size_t alignment, std::size_t& wanted);
    enum class Miss : unsigned char { None, NotReady, Alignment, Exhausted, NoChunk };
    // The placement both allocate and try_allocate make; `out` is set only with Miss::None.
    [[nodiscard]] Miss take(std::size_t size, std::size_t alignment, Allocation& out, std::size_t& wanted);

    gpu::Device* device_ = nullptr;
    gpu::UploadPlace place_ = gpu::UploadPlace::Host;
    bool local_ = false;
    bool writable_ = false;
    bool chunks_ = false;
    std::vector<std::vector<Chunk>> chunk_slots_;  // by frame slot; released when the slot begins again
    std::size_t chunk_bytes_made_ = 0;
    gpu::BufferRef buffer_;
    const char* name_ = "";
    std::byte* mapped_ = nullptr;
    // Stable until initialize replaces the buffer.
    gpu::Address gpu_base_ = 0;
    std::size_t bytes_per_frame_ = 0;
    std::size_t capacity_ = 0;
    std::size_t segment_base_ = 0;
    std::uint64_t epoch_ = 0;
    std::size_t cursor_ = 0;
    std::size_t spill_cursor_ = 0;
    // Spill bytes the current frame took.
    std::size_t frame_spill_ = 0;
    std::size_t high_water_ = 0;
    std::size_t requested_ = 0;
    // The quiet window (kQuietFrames frames and kQuietNs): its peak use or request, how many frames it has and when its first
    // began (steady clock), whether the last full one was quiet enough to shrink after (and its peak then), and the capacity
    // the ring first had (kept across reset).
    std::size_t window_peak_ = 0;
    std::size_t shrink_peak_ = 0;
    unsigned window_frames_ = 0;
    std::uint64_t window_start_ns_ = 0;
    bool shrink_ready_ = false;
    bool shrink_moment_ = false;
    std::size_t floor_capacity_ = 0;
    unsigned frames_in_flight_ = 0;
    unsigned active_slot_ = 0;
    bool frame_ready_ = false;
    bool segment_allocation_pending_ = true;
    std::uint64_t resource_identity_ = 0;
    std::vector<std::uint64_t> slot_generations_;
    std::size_t peak_bytes_per_frame_ = 0;
    // The buffer a worker makes (make_in_background) and its bytes; reset waits for it and drops it.
    std::future<gpu::UploadMemory> making_;
    std::size_t making_capacity_ = 0;
    std::size_t making_kept_ = 0;
    // The kept region: the bytes wanted (kept across reset) and those of this buffer, at kept_base_; the positions of its
    // first held byte and its end (they only grow); its blocks, oldest first: each one's end and the frame (frame_count_)
    // it was released in, or none.
    std::size_t kept_bytes_ = 0;
    std::size_t span_limit_ = 0;
    bool kept_forgone_ = false;  // forgo_kept: kept across reset
    std::size_t kept_size_ = 0;
    std::size_t kept_base_ = 0;
    std::uint64_t kept_head_ = 0;
    std::uint64_t kept_tail_ = 0;
    std::uint64_t kept_identity_ = 0;
    std::uint64_t frame_count_ = 0;
    struct KeptBlock {
        std::uint64_t end = 0;
        std::uint64_t released = std::numeric_limits<std::uint64_t>::max();
    };
    std::deque<KeptBlock> kept_blocks_;
};

// A mapped upload buffer that lives until it is released (RenderCore's resident decoded vertices).
using UploadBuffer = gpu::UploadMemory;

// A renderer's draw-data ring as remake_upload_rings makes it: its name, its segments, and whether it takes chunks.
struct UploadRingSlot {
    UploadRing* ring = nullptr;
    const char* name = "";
    unsigned segments = 0;
    bool chunks = false;
    gpu::UploadUse use = gpu::UploadUse::Any;  // what the GPU reads it as (gpu::create_upload_memory)
};

// What the frame starting at `frame_index` makes again (the four renderers' one choice): no ring when none wants a new
// size or a growth failed before, else the rings that want one; every ring each kRingStressFrames frames under
// --diagnostics ring-stress.
enum class RingRemake : std::uint8_t { None, Wanted, All };
[[nodiscard]] RingRemake upload_rings_due(std::span<const UploadRingSlot> rings, std::uint64_t frame_index,
                                          bool failed) noexcept;

// At a frame boundary, with no wait for the GPU: each ring that wants a new size (UploadRing::wants_new_size) has its new
// buffer made by a worker, and is made again on it at the first boundary after it is made; at once where its next frame
// would not fit (UploadRing::must_grow_now), and every ring under `all` (--diagnostics ring-stress). The others are
// untouched. The old buffers and chunks go to `old` for the caller to release once the frames that read them are done. A
// growth that cannot be made keeps the size the ring had and sets `failed` (the caller stops asking). Returns whether
// any ring was made again; throws when one cannot be made even at its old size.
bool remake_upload_rings(gpu::Device* device, std::span<const UploadRingSlot> rings, bool all, bool& failed,
                         std::vector<gpu::BufferRef>& old);

}  // namespace galaxy::render
