// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "render/rt/rt_geometry.h"

#include <algorithm>
#include <cstdio>

namespace galaxy::render::rt {

namespace {

constexpr std::uint64_t aligned(std::uint64_t bytes) noexcept {
    return (std::max<std::uint64_t>(bytes, kRangeAlign) + kRangeAlign - 1u) & ~(kRangeAlign - 1u);
}

bool same_shape(const TriangleInput& a, const TriangleInput& b) noexcept {
    return a.vertex_count == b.vertex_count && a.index_count == b.index_count && a.index_bytes == b.index_bytes &&
           a.position_stride == b.position_stride && (a.indices != 0u) == (b.indices != 0u);
}

bool same_input(const TriangleInput& a, const TriangleInput& b) noexcept {
    return same_shape(a, b) && a.positions == b.positions && a.indices == b.indices && a.own_buffer == b.own_buffer;
}

bool nothing(const TriangleInput& input) noexcept {
    return input.triangles() == 0u || (input.positions == 0u && input.own_buffer == kNoBuffer);
}

}  // namespace

Range RangePages::take(std::uint64_t bytes) {
    bytes = aligned(bytes);
    constexpr std::uint32_t kNone = ~0u;
    std::uint32_t chosen = kNone;
    std::uint64_t chosen_offset = 0u;
    for (std::uint32_t i = 0; i < pages_.size(); ++i) {
        const Page& page = pages_[i];
        if (!page.here || page.free_bytes < bytes || (chosen != kNone && page.free_bytes >= pages_[chosen].free_bytes)) {
            continue;
        }
        auto fit = page.free.end();
        for (auto it = page.free.begin(); it != page.free.end(); ++it) {
            if (it->second >= bytes && (fit == page.free.end() || it->second < fit->second)) {
                fit = it;
            }
        }
        if (fit != page.free.end()) {
            chosen = i;
            chosen_offset = fit->first;
        }
    }
    if (chosen == kNone) {
        return {};
    }
    Page& page = pages_[chosen];
    const auto range = page.free.find(chosen_offset);
    const std::uint64_t size = range->second;
    page.free.erase(range);
    if (size > bytes) {
        page.free.emplace(chosen_offset + bytes, size - bytes);
    }
    page.free_bytes -= bytes;
    return {chosen, chosen_offset, bytes};
}

void RangePages::give_back(const Range& range) {
    if (range.size == 0u || range.page >= pages_.size() || !pages_[range.page].here) {
        return;
    }
    Page& page = pages_[range.page];
    std::uint64_t start = range.offset, length = range.size;
    const auto next = page.free.lower_bound(range.offset);
    if (next != page.free.begin()) {
        const auto previous = std::prev(next);
        if (previous->first + previous->second == start) {
            start = previous->first;
            length += previous->second;
            page.free.erase(previous);
        }
    }
    if (next != page.free.end() && range.offset + range.size == next->first) {
        length += next->second;
        page.free.erase(next);
    }
    page.free.emplace(start, length);
    page.free_bytes += range.size;
}

void RangePages::add_page(std::uint32_t page, std::uint64_t bytes) {
    if (pages_.size() <= page) {
        pages_.resize(page + 1u);
    }
    pages_[page] = Page{};
    pages_[page].bytes = pages_[page].free_bytes = bytes;
    pages_[page].free.emplace(0u, bytes);
    pages_[page].here = true;
}

std::uint32_t RangePages::empty_page() const noexcept {
    for (std::uint32_t i = 0; i < pages_.size(); ++i) {
        if (pages_[i].here && pages_[i].free_bytes == pages_[i].bytes) {
            return i;
        }
    }
    return ~0u;
}

void RangePages::drop_page(std::uint32_t page) {
    if (page < pages_.size()) {
        pages_[page] = Page{};
    }
}

std::uint64_t RangePages::page_bytes() const noexcept {
    std::uint64_t bytes = 0u;
    for (const Page& page : pages_) {
        bytes += page.here ? page.bytes : 0u;
    }
    return bytes;
}

std::uint64_t RangePages::used_bytes() const noexcept {
    std::uint64_t bytes = 0u;
    for (const Page& page : pages_) {
        bytes += page.here ? page.bytes - page.free_bytes : 0u;
    }
    return bytes;
}

std::uint32_t RangePages::pages() const noexcept {
    std::uint32_t count = 0u;
    for (const Page& page : pages_) {
        count += page.here ? 1u : 0u;
    }
    return count;
}

Range Geometry::take_structure(std::uint64_t bytes) {
    Range range = pages_.take(bytes);
    if (!range) {
        const std::uint64_t page_bytes = std::max(aligned(bytes), kStructurePage);
        const std::uint32_t page = backend_.make_page(page_bytes, false);
        if (page == ~0u) {
            return {};
        }
        pages_.add_page(page, page_bytes);
        range = pages_.take(bytes);
    }
    return range;
}

Range Geometry::take_scratch(std::uint64_t bytes) {
    bytes = aligned(bytes);
    if (scratch_page_ == ~0u || bytes > scratch_bytes_) {
        // A larger page: the one in use may still be read by what this frame recorded.
        const std::uint64_t page_bytes = std::max(bytes, kScratchPage);
        const std::uint32_t page = backend_.make_page(page_bytes, true);
        if (page == ~0u) {
            return {};
        }
        if (scratch_page_ != ~0u) {
            retired_scratch_.emplace_back(frame_index_, scratch_page_);
        }
        scratch_page_ = page;
        scratch_bytes_ = page_bytes;
        scratch_used_ = 0u;
    }
    if (scratch_used_ + bytes > scratch_bytes_) {
        // The page is used again from its start once what used it is done.
        if (built_since_barrier_) {
            backend_.barrier();
            built_since_barrier_ = false;
        }
        scratch_used_ = 0u;
    }
    const Range range{scratch_page_, scratch_used_, bytes};
    scratch_used_ += bytes;
    return range;
}

void Geometry::retire(Entry& entry) {
    if (entry.structure) {
        retired_.push_back({frame_index_, entry.structure});
        --stats_.structures;
        stats_.triangles -= entry.input.triangles();
        stats_.compacted -= entry.state == State::Compacted ? 1u : 0u;
    }
    if (entry.micromap) {
        retired_.push_back({frame_index_, entry.micromap, true});
        --stats_.micromaps;
        stats_.micromap_bytes -= entry.micromap.range.size;
    }
    if (entry.omm.buffer != kNoBuffer) {
        retired_buffers_.emplace_back(frame_index_, entry.omm.buffer);
    }
    entry.micromap = Structure{};
    entry.omm = MicromapInput{};
    entry.omm_tag = 0u;
    entry.input.micromap = 0u;
    entry.input.micromap_buffer = kNoBuffer;
    entry.structure = Structure{};
    entry.built_bytes = 0u;
    entry.state = State::Waiting;
}

void Geometry::release_retired() {
    std::erase_if(retired_, [this](Retired& retired) {
        if (retired.frame + kFramesToRelease > frame_index_) {
            return false;
        }
        const Range range = retired.structure.range;
        if (retired.micromap) {
            backend_.free_micromap(retired.structure);
        } else {
            backend_.free_structure(retired.structure);
        }
        pages_.give_back(range);
        return true;
    });
    std::erase_if(retired_buffers_, [this](const std::pair<std::uint64_t, std::uint32_t>& retired) {
        if (retired.first + kFramesToRelease > frame_index_) {
            return false;
        }
        backend_.free_buffer(retired.second);
        return true;
    });
    std::erase_if(retired_scratch_, [this](const std::pair<std::uint64_t, std::uint32_t>& retired) {
        if (retired.first + kFramesToRelease > frame_index_) {
            return false;
        }
        backend_.free_page(retired.second);
        return true;
    });
    // Empty pages go, but for one that stays for the next scene.
    while (pages_.pages() > 1u) {
        const std::uint32_t empty = pages_.empty_page();
        if (empty == ~0u) {
            break;
        }
        backend_.free_page(empty);
        pages_.drop_page(empty);
    }
}

void Geometry::want(std::uint64_t key, const TriangleInput& input) {
    if (nothing(input)) {
        return;
    }
    Entry& entry = entries_[key];
    if (entry.kind == BuildKind::Moving) {
        // A key that named a moving mesh: what it built is that mesh's, and it is refitted no more.
        std::erase(moving_, key);
        retire(entry);
        entry.kind = BuildKind::Static;
        entry.moved = false;
    }
    if (entry.queued) {
        // Not built yet: it is built from what is wanted now. A form wanted again before its build (the plain form at
        // the tracer's start, then the curved one the first walked frame asks) is the one the items' words name; built
        // from the first, a hit's triangle read another form's corners (RTAAA-044: File Select's faceted planets).
        entry.input = input;
        return;
    }
    if (entry.structure && same_input(entry.input, input)) {
        return;
    }
    // A key given to other vertices: the structure it had is the old mesh's.
    retire(entry);
    entry.input = input;
    entry.kind = BuildKind::Static;
    queue_build(key, entry);
}

void Geometry::queue_build(std::uint64_t key, Entry& entry) {
    entry.queued = true;
    entry.released = false;
    queue_.push_back(key);
    ++stats_.waiting;
}

void Geometry::leave_queue(Entry& entry) noexcept {
    if (entry.queued) {
        --(entry.aside ? stats_.refused_waiting : stats_.waiting);
    }
    entry.queued = entry.aside = false;
    entry.refusals = 0u;
    entry.retry_frame = 0u;
}

void Geometry::drawn_at(std::uint64_t key, float distance_sq) {
    // Released past the ceiling while nothing drew it, and drawn now: nobody else asks for it again (a mesh is wanted
    // once, when it arrives).
    if (const auto found = entries_.find(key); found != entries_.end() && found->second.released) {
        queue_build(key, found->second);
        ++stats_.wanted_again;
    }
    if (drawn_waiting_.size() < 65536u && distance_sq >= 0.0f) {
        drawn_waiting_.emplace_back(distance_sq, key);
    }
}

// The queue with the meshes the last frame drew first, the nearest first; the others after them in their order.
void Geometry::order_queue() {
    if (drawn_waiting_.empty() || queue_.size() < 2u) {
        drawn_waiting_.clear();
        return;
    }
    std::sort(drawn_waiting_.begin(), drawn_waiting_.end());
    std::deque<std::uint64_t> ordered;
    std::unordered_map<std::uint64_t, bool> first;
    first.reserve(drawn_waiting_.size());
    for (const auto& [distance_sq, key] : drawn_waiting_) {
        const auto found = entries_.find(key);
        if (found != entries_.end() && found->second.queued && !found->second.aside && first.emplace(key, true).second) {
            ordered.push_back(key);
        }
    }
    drawn_waiting_.clear();
    if (ordered.empty()) {
        return;
    }
    for (const std::uint64_t key : queue_) {
        if (first.find(key) == first.end()) {
            ordered.push_back(key);  // a key queued twice (forgotten, wanted again) keeps both places, as before
        }
    }
    queue_.swap(ordered);
}

void Geometry::move(std::uint64_t key, const TriangleInput& input, bool rebuild) {
    if (nothing(input)) {
        return;
    }
    const auto [found, fresh] = entries_.try_emplace(key);
    Entry& entry = found->second;
    if (fresh || entry.kind != BuildKind::Moving) {
        if (!fresh) {
            // A key that named a mesh standing still: its structure and its place in the queue are that mesh's.
            leave_queue(entry);
            entry.released = false;
            retire(entry);
        }
        moving_.push_back(key);
        entry.kind = BuildKind::Moving;
    } else if (entry.structure && (!same_shape(entry.input, input) || entry.input.indices != input.indices)) {
        // An update may move vertices only (DXR, "Acceleration structure update constraints"): other counts, or
        // indices from another buffer, whose contents may differ, are built anew.
        retire(entry);
    }
    entry.input = input;
    entry.moved = true;
    entry.refit_only = false;  // move_refitted sets it again
    entry.remade = false;      // move_remade sets it again
    entry.named_frame = frame_index_;
    if (rebuild) {
        entry.refits = kRefitsToRebuild;
    }
}

void Geometry::move_refitted(std::uint64_t key, const TriangleInput& input) {
    move(key, input);
    const auto found = entries_.find(key);
    if (found != entries_.end() && found->second.kind == BuildKind::Moving) {
        found->second.refit_only = true;
    }
}

void Geometry::move_remade(std::uint64_t key, const TriangleInput& input) {
    move(key, input);
    const auto found = entries_.find(key);
    if (found != entries_.end() && found->second.kind == BuildKind::Moving) {
        found->second.remade = true;
    }
}

void Geometry::hold(std::uint64_t key) noexcept {
    const auto found = entries_.find(key);
    if (found == entries_.end() || found->second.kind != BuildKind::Moving) {
        return;
    }
    found->second.named_frame = frame_index_;
    ++held_;
}

void Geometry::forget(std::uint64_t key) {
    const auto found = entries_.find(key);
    if (found == entries_.end()) {
        return;
    }
    leave_queue(found->second);
    retire(found->second);
    if (found->second.kind == BuildKind::Moving) {
        std::erase(moving_, key);
    }
    entries_.erase(found);
}

void Geometry::clear() noexcept {
    for (auto& [key, entry] : entries_) {
        backend_.free_structure(entry.structure);
        backend_.free_micromap(entry.micromap);
        if (entry.omm.buffer != kNoBuffer) {
            backend_.free_buffer(entry.omm.buffer);
        }
    }
    for (Retired& retired : retired_) {
        if (retired.micromap) {
            backend_.free_micromap(retired.structure);
        } else {
            backend_.free_structure(retired.structure);
        }
    }
    for (const auto& [frame, buffer] : retired_buffers_) {
        backend_.free_buffer(buffer);
    }
    retired_buffers_.clear();
    micromap_queue_.clear();
    entries_.clear();
    queue_.clear();
    aside_.clear();
    refusals_told_ = 0u;
    drawn_waiting_.clear();
    moving_.clear();
    retired_.clear();
    retired_scratch_.clear();
    asked_.clear();
    to_ask_.clear();
    pages_ = RangePages{};  // the pages themselves go with the back end's stop
    scratch_page_ = ~0u;
    scratch_bytes_ = scratch_used_ = 0u;
    budget_ = budget_used_ = 0u;
    stats_ = GeometryStats{};
}

bool Geometry::lacks(const char* what, std::uint64_t bytes) noexcept {
    lacked_ = what;
    lacked_bytes_ = bytes;
    return false;
}

void Geometry::refuse(std::uint64_t key, Entry& entry) {
    entry.retry_frame = frame_index_ + std::min(1u << std::min(entry.refusals, 16u), kMostFramesToRetry);
    ++stats_.refused;
    if (entry.refusals++ == 0u && refusals_told_ < kMostRefusalsTold) {
        ++refusals_told_;
        std::fprintf(stderr, "[rt] frame %llu: mesh %llx (%u triangles) got no structure: %s (%llu bytes); it is tried again, the others are built meanwhile%s\n",
                     static_cast<unsigned long long>(frame_index_), static_cast<unsigned long long>(key), entry.input.triangles(), lacked_,
                     static_cast<unsigned long long>(lacked_bytes_), refusals_told_ == kMostRefusalsTold ? " (no more of these lines)" : "");
    }
}

// The scratch is taken before a structure: a structure is made only for a build recorded at once, so none is ever named
// before it is built.
bool Geometry::build(Entry& entry, bool refit) {
    // A refit keeps the counts, formats and flags its build had, on which alone the sizes depend.
    const BuildSizes sizes = refit ? entry.sizes : backend_.sizes(entry.input, entry.kind);
    if (!refit && sizes.structure == 0u) {
        return lacks("the device gave no size for it", 0u);
    }
    const Range scratch = take_scratch(refit ? sizes.update_scratch : sizes.build_scratch);
    if (!scratch) {
        return lacks("no memory for its build's scratch", refit ? sizes.update_scratch : sizes.build_scratch);
    }
    if (!refit && (!entry.structure || entry.built_bytes < sizes.structure)) {
        retire(entry);
        const Range range = take_structure(sizes.structure);
        if (!range) {
            return lacks("no memory for a page of structures", sizes.structure);
        }
        entry.structure = backend_.make_structure(range, false);
        if (!entry.structure) {
            pages_.give_back(range);
            return lacks("the device did not place it in its page", sizes.structure);
        }
        entry.built_bytes = range.size;
        ++stats_.structures;
        stats_.triangles += entry.input.triangles();
    }
    backend_.build(entry.input, entry.kind, entry.structure, scratch, refit);
    built_since_barrier_ = true;
    if (!refit) {
        entry.sizes = sizes;
    }
    entry.state = State::Built;
    entry.used_frame = frame_index_;
    entry.refusals = 0u;
    entry.retry_frame = 0u;
    return true;
}

// Past the ceiling, the least recently named static structures go, down to seven eighths of it (what retired
// structures still hold is counted gone). What the mesh is built from stays known: the first draw that asks for it
// (drawn_at) has it built again.
void Geometry::keep_under_ceiling() {
    const std::uint64_t budget = backend_.memory_budget();
    ceiling_ = budget != 0u ? std::min(budget / kBudgetShare, kStructureCeiling) : kStructureCeiling;
    stats_.ceiling = ceiling_;
    std::uint64_t live = pages_.used_bytes();
    for (const Retired& retired : retired_) {
        live -= std::min(live, retired.structure.range.size);
    }
    if (live <= ceiling_) {
        return;
    }
    for (const std::uint64_t key : moving_) {
        live -= std::min(live, entries_[key].structure.range.size);  // not of those that can go
    }
    if (live <= ceiling_) {
        return;
    }
    std::vector<std::pair<std::uint64_t, std::uint64_t>> oldest;  // used frame, key
    for (const auto& [key, entry] : entries_) {
        if (entry.kind == BuildKind::Static && entry.structure && !entry.queued && entry.used_frame + kFramesToForget < frame_index_) {
            oldest.emplace_back(entry.used_frame, key);
        }
    }
    std::sort(oldest.begin(), oldest.end());
    const std::uint64_t goal = ceiling_ / 8u * 7u;
    for (const auto& [used, key] : oldest) {
        if (live <= goal) {
            break;
        }
        Entry& entry = entries_[key];
        live -= std::min(live, entry.structure.range.size);
        retire(entry);
        entry.released = true;
        if (stats_.released++ == 0u) {  // told once a start
            std::fprintf(stderr, "[rt] frame %llu: the structures of standing meshes passed their ceiling of %llu MB: those not drawn lately go, built again when drawn\n",
                         static_cast<unsigned long long>(frame_index_), static_cast<unsigned long long>(ceiling_ >> 20u));
        }
    }
}

void Geometry::frame(void* commands, unsigned frame_slot, std::uint64_t frame_index, std::uint64_t budget_triangles,
                     const std::chrono::steady_clock::time_point* until) {
    const auto past = [until] { return until != nullptr && std::chrono::steady_clock::now() >= *until; };
    frame_index_ = frame_index;
    stats_.built_triangles = 0u;
    stats_.builds = stats_.compactions = 0u;
    release_retired();
    keep_under_ceiling();
    // The builds this frame slot's last frame timed (the caller learns the rate from them).
    const unsigned timed_slot = frame_slot % kFramesInFlight;
    stats_.timed_ticks = backend_.timed_ticks(kTimedBuilds, frame_slot);
    stats_.timed_triangles = stats_.timed_ticks != 0u ? timed_triangles_[timed_slot] : 0u;
    backend_.begin(commands, frame_slot);
    scratch_used_ = 0u;
    built_since_barrier_ = false;
    const bool timing = !queue_.empty();
    if (timing) {
        backend_.time_mark(kTimedBuilds, false);
    }

    // What moves and no frame has named for a while is forgotten.
    for (std::size_t i = 0; i < moving_.size();) {
        if (frame_index - entries_[moving_[i]].named_frame > kFramesToForget) {
            forget(moving_[i]);  // takes it out of moving_
        } else {
            ++i;
        }
    }

    // What the device refused and is due again.
    std::erase_if(aside_, [this](std::uint64_t key) {
        const auto found = entries_.find(key);
        if (found == entries_.end() || !found->second.aside) {
            return true;  // forgotten since, or it moves now
        }
        if (found->second.retry_frame > frame_index_) {
            return false;
        }
        found->second.aside = false;
        --stats_.refused_waiting;
        ++stats_.waiting;
        queue_.push_back(key);
        return true;
    });
    // What stands still: what the last frame drew first, the nearest first; then the oldest; within the budget (one
    // build at least).
    order_queue();
    std::uint64_t used = 0u;
    bool any = false;
    std::uint32_t refusals = 0u;
    const bool askable = until == nullptr || queue_.empty() || backend_.sizes_ready();  // else the warming comes again
    while (askable && !queue_.empty()) {
        const std::uint64_t key = queue_.front();
        const auto found = entries_.find(key);
        if (found == entries_.end() || !found->second.queued || found->second.aside) {
            queue_.pop_front();
            continue;
        }
        Entry& entry = found->second;
        const std::uint64_t triangles = entry.input.triangles();
        if (any && (past() || (budget_triangles != 0u && used + triangles > budget_triangles))) {
            break;
        }
        queue_.pop_front();
        if (!build(entry, false)) {
            refuse(key, entry);
            entry.aside = true;
            aside_.push_back(key);
            --stats_.waiting;
            ++stats_.refused_waiting;
            if (++refusals >= kMostRefusals) {
                break;
            }
            continue;
        }
        leave_queue(entry);
        to_ask_.push_back(key);
        used += triangles;
        any = true;
        ++stats_.builds;
        stats_.built_triangles += triangles;
    }
    // Then the micromaps whose input a pass wrote, each with its structure built again over it; one refused goes behind
    // the others until it is due again.
    for (std::size_t left = micromap_queue_.size(); left != 0u; --left) {
        const std::uint64_t key = micromap_queue_.front();
        const auto found = entries_.find(key);
        if (found == entries_.end() || found->second.omm.buffer == kNoBuffer || found->second.micromap || !found->second.structure ||
            found->second.queued) {
            micromap_queue_.pop_front();
            continue;
        }
        Entry& entry = found->second;
        const std::uint64_t triangles = entry.input.triangles();
        const bool due = entry.retry_frame <= frame_index;
        if (due && any && (past() || (budget_triangles != 0u && used + triangles > budget_triangles))) {
            break;
        }
        micromap_queue_.pop_front();
        if (!due || !build_with_micromap(entry)) {
            micromap_queue_.push_back(key);
            if (due) {
                refuse(key, entry);
                if (++refusals >= kMostRefusals) {
                    break;
                }
            }
            continue;
        }
        to_ask_.push_back(key);
        used += triangles;
        any = true;
        ++stats_.builds;
        stats_.built_triangles += triangles;
    }
    if (budget_triangles != 0u) {
        stats_.most_built_triangles = std::max(stats_.most_built_triangles, used);
    }
    budget_ = budget_triangles;  // what is left of it is the moving meshes' first builds' (refit)
    budget_used_ = used;
    if (built_since_barrier_) {
        backend_.barrier();
        built_since_barrier_ = false;
    }
    if (timing) {
        backend_.time_mark(kTimedBuilds, true);
        timed_triangles_[timed_slot] = used;
    }

    // The sizes asked in this frame slot's last frame are readable now: the renderer waited for that frame before it
    // began this one, and the slot's next asks (below) overwrite them. Each structure they make smaller is copied into a
    // range of that size.
    bool copied = false;
    for (auto batch = asked_.begin(); batch != asked_.end();) {
        if (batch->frame_slot != frame_slot || batch->frame >= frame_index) {
            ++batch;
            continue;
        }
        for (std::uint32_t slot = 0; slot < batch->keys.size(); ++slot) {
            const auto found = entries_.find(batch->keys[slot]);
            if (found == entries_.end() || found->second.state != State::SizeAsked || found->second.asked_frame != batch->frame) {
                continue;
            }
            Entry& entry = found->second;
            const std::uint64_t bytes = aligned(backend_.compacted_size(slot, frame_slot));
            entry.state = State::Compacted;
            ++stats_.compacted;
            if (bytes <= kRangeAlign || bytes >= entry.structure.range.size) {
                continue;  // no answer, or nothing to gain: it stays as built
            }
            const Range range = take_structure(bytes);
            Structure smaller = range ? backend_.make_structure(range, false) : Structure{};
            if (!smaller) {
                pages_.give_back(range);
                continue;
            }
            backend_.compact(entry.structure, smaller);
            retired_.push_back({frame_index_, entry.structure});
            entry.structure = smaller;
            entry.built_bytes = range.size;
            copied = true;
            ++stats_.compactions;
        }
        batch = asked_.erase(batch);
    }
    if (copied) {
        backend_.barrier();
    }

    // The sizes of what was built: asked here, read when this frame slot comes round.
    if (!to_ask_.empty()) {
        Asked batch;
        batch.frame = frame_index;
        batch.frame_slot = frame_slot;
        while (!to_ask_.empty() && batch.keys.size() < kSizeSlots) {
            const std::uint64_t key = to_ask_.front();
            to_ask_.pop_front();
            const auto found = entries_.find(key);
            if (found == entries_.end() || found->second.state != State::Built || found->second.kind != BuildKind::Static) {
                continue;
            }
            backend_.ask_compacted_size(found->second.structure, static_cast<std::uint32_t>(batch.keys.size()));
            found->second.state = State::SizeAsked;
            found->second.asked_frame = frame_index;
            batch.keys.push_back(key);
        }
        if (!batch.keys.empty()) {
            asked_.push_back(std::move(batch));
        }
    }
    backend_.end_size_asks();

    stats_.structure_bytes = pages_.used_bytes();
    stats_.page_bytes = pages_.page_bytes() + scratch_bytes_;
}

void Geometry::refit() {
    stats_.refits = stats_.rebuilds = stats_.rebuilds_held = 0u;
    stats_.held = held_;
    held_ = 0u;
    stats_.refit_triangles = 0u;
    stats_.moving_waiting = 0u;
    std::uint32_t rebuilt = 0u;  // this frame's rebuilds of structures that were there
    // A mesh met for the first time (a zone's actors) is built within what the frame's budget left, the oldest named
    // first and one a frame at least, so none waits longer than the meshes named before it; until then it casts nothing
    // (name() is 0). One past the budget is named again next frame with that frame's vertices.
    bool first_built = false;
    for (const std::uint64_t key : moving_) {
        Entry& entry = entries_[key];
        if (!entry.moved) {
            continue;
        }
        entry.moved = false;
        const bool first = !entry.structure;
        if (first && entry.retry_frame > frame_index_) {
            ++stats_.moving_waiting;  // refused, not due again yet
            continue;
        }
        const bool skin = (key & kSkinKeyBit) != 0u;  // never waits (kSkinKeyBit)
        if (first && !skin && budget_ != 0u && first_built && budget_used_ + entry.input.triangles() > budget_) {
            ++stats_.moving_waiting;
            continue;
        }
        bool refit = !first && !entry.remade && (entry.refit_only || entry.refits + 1u < kRefitsToRebuild);
        const bool held_back = !first && !refit && !entry.remade && rebuilt >= kMostRebuildsPerFrame;
        if (held_back) {
            refit = true;  // due, past the frame's rebuilds: refitted now, rebuilt in a coming frame
        }
        if (build(entry, refit)) {
            if (held_back) {
                ++stats_.rebuilds_held;
                ++stats_.refits;
                stats_.refit_triangles += entry.input.triangles();
                continue;  // its refits stay where they were: still due
            }
            rebuilt += !first && !refit && !entry.remade ? 1u : 0u;
            if (first) {
                first_built = true;
                budget_used_ += entry.input.triangles();
            }
            // A first build starts the cycle at the key's own point in it: the rebuilds of meshes that arrive in one
            // frame (a zone's actors) fall in different frames.
            entry.refits = refit ? entry.refits + 1u : first ? static_cast<std::uint32_t>(key % kRefitsToRebuild) : 0u;
            ++(refit ? stats_.refits : stats_.rebuilds);
            stats_.refit_triangles += entry.input.triangles();
        } else if (first) {
            ++stats_.moving_waiting;
            refuse(key, entry);
        }
    }
    if (budget_ != 0u) {
        stats_.most_built_triangles = std::max(stats_.most_built_triangles, budget_used_);
    }
    if (built_since_barrier_) {
        backend_.barrier();
        built_since_barrier_ = false;
    }
    stats_.structure_bytes = pages_.used_bytes();
    stats_.page_bytes = pages_.page_bytes() + scratch_bytes_;
}

// The micromap, then the structure over it in a range of its own; the old structure is retired only once both are
// recorded, so a frame names one or the other, never none.
bool Geometry::build_with_micromap(Entry& entry) {
    const BuildSizes micromap_sizes = backend_.micromap_sizes(entry.omm);
    if (micromap_sizes.structure == 0u) {
        return lacks("the device gave no size for its micromap yet", 0u);  // no page or buffer for the query to name
    }
    const Range micromap_range = take_structure(micromap_sizes.structure);
    if (!micromap_range) {
        return lacks("no memory for its micromap", micromap_sizes.structure);
    }
    Structure micromap = backend_.make_micromap(micromap_range);
    if (!micromap) {
        pages_.give_back(micromap_range);
        return lacks("the device did not place its micromap in its page", micromap_sizes.structure);
    }
    const Range micromap_scratch = take_scratch(micromap_sizes.build_scratch);
    if (!micromap_scratch) {
        backend_.free_micromap(micromap);
        pages_.give_back(micromap_range);
        return lacks("no memory for its micromap's scratch", micromap_sizes.build_scratch);
    }
    backend_.build_micromap(entry.omm, micromap, micromap_scratch);
    TriangleInput input = entry.input;
    input.micromap = micromap.handle;
    input.micromap_buffer = entry.omm.buffer;
    input.micromap_indices = entry.omm.indices_at;
    input.micromap_level = entry.omm.level;
    const BuildSizes sizes = backend_.sizes(input, BuildKind::Static);
    const Range range = take_structure(sizes.structure);
    Structure structure = range ? backend_.make_structure(range, false) : Structure{};
    const Range scratch = structure ? take_scratch(sizes.build_scratch) : Range{};
    if (!scratch) {
        // The micromap's build is recorded: it goes once no frame can still run it.
        if (structure) {
            backend_.free_structure(structure);
        }
        if (range) {
            pages_.give_back(range);
        }
        retired_.push_back({frame_index_, micromap, true});
        return lacks("no memory for its structure over its micromap", sizes.structure);
    }
    backend_.build(input, BuildKind::Static, structure, scratch, false);
    built_since_barrier_ = true;
    retired_.push_back({frame_index_, entry.structure});
    stats_.compacted -= entry.state == State::Compacted ? 1u : 0u;
    entry.structure = structure;
    entry.built_bytes = range.size;
    entry.sizes = sizes;
    entry.state = State::Built;
    entry.used_frame = frame_index_;
    entry.micromap = micromap;
    entry.refusals = 0u;
    entry.retry_frame = 0u;
    // The two builds read the input (the micromap's states and descriptors, the structure's micromap indices) and
    // nothing after them (DXR, BuildRaytracingAccelerationStructure: "GPU-side input resources are not referenced
    // after the build has finished executing"); only the micromap itself is read by rays. The buffer goes once no
    // frame can run the builds.
    retired_buffers_.emplace_back(frame_index_, entry.omm.buffer);
    entry.omm.buffer = kNoBuffer;
    input.micromap_buffer = kNoBuffer;
    input.micromap_indices = 0u;
    entry.input = input;
    ++stats_.micromaps;
    ++stats_.micromaps_built;
    stats_.micromap_bytes += micromap.range.size;
    return true;
}

bool Geometry::takes_micromap(std::uint64_t key) const noexcept {
    const auto found = entries_.find(key);
    return found != entries_.end() && found->second.kind == BuildKind::Static && found->second.structure && !found->second.queued &&
           !found->second.micromap && found->second.omm.buffer == kNoBuffer;
}

bool Geometry::give_micromap(std::uint64_t key, const MicromapInput& input, std::uint32_t tag) {
    if (!takes_micromap(key) || input.buffer == kNoBuffer || input.triangles != entries_[key].input.triangles()) {
        return false;
    }
    Entry& entry = entries_[key];
    entry.omm = input;
    entry.omm_tag = tag;
    micromap_queue_.push_back(key);
    return true;
}

bool Geometry::drop_micromap(std::uint64_t key) {
    const auto found = entries_.find(key);
    if (found == entries_.end() || found->second.kind != BuildKind::Static ||
        (!found->second.micromap && found->second.omm.buffer == kNoBuffer)) {
        return false;
    }
    Entry& entry = found->second;
    std::erase(micromap_queue_, key);
    if (!entry.micromap) {
        // Given, not built yet: the structure without it stays.
        retired_buffers_.emplace_back(frame_index_, entry.omm.buffer);
        entry.omm = MicromapInput{};
        entry.omm_tag = 0u;
        return true;
    }
    // Built over it: built again from the same triangles, without it.
    const TriangleInput input = entry.input;
    retire(entry);
    entry.input = input;
    entry.input.micromap = 0u;
    entry.input.micromap_buffer = kNoBuffer;
    entry.input.micromap_indices = 0u;
    entry.input.micromap_level = TriangleInput{}.micromap_level;
    if (!entry.queued) {
        queue_build(key, entry);
    }
    return true;
}

std::uint32_t Geometry::triangles(std::uint64_t key) const noexcept {
    const auto found = entries_.find(key);
    return found != entries_.end() ? found->second.input.triangles() : 0u;
}

std::uint32_t Geometry::micromap_tag(std::uint64_t key) const noexcept {
    const auto found = entries_.find(key);
    return found != entries_.end() && found->second.micromap ? found->second.omm_tag : 0u;
}

std::uint64_t Geometry::name(std::uint64_t key) const noexcept {
    const auto found = entries_.find(key);
    if (found == entries_.end()) {
        return 0u;
    }
    found->second.used_frame = frame_index_;
    return found->second.structure.name;
}

}  // namespace galaxy::render::rt
