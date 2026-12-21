// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The material instances' blocks in GPU memory (FRAME-MODEL 2.11, R3.2d): one block per instance and form while its
// values hold still, written once when they change and read by every frame after; while they change from step to step
// the walk writes them into the frame's constant ring instead (one per frame in flight). A block given up is kept until
// every frame that may read it has finished: it is held through the next walk's start, which notes the fence of the frames
// submitted by then, and freed when that fence has passed. Render thread only.

#include "galaxy/render/gpu_types.h"
#include "render/core/frame_core.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace galaxy::render::core {

class InstanceBlocks {
public:
    void initialize(gpu::Device* device) { device_ = device; }
    // A lost card: its memory goes with every block; the walks write them again.
    void lose_device() noexcept {
        blocks_.clear();
        free_.clear();
        held_.clear();
        fenced_.clear();
        pages_.clear();
        page_ = {};
        page_used_ = page_capacity_ = 0u;
        device_ = nullptr;
    }

    // The block of `instance` and form slot `slot` holding the values of list `version`, or null.
    [[nodiscard]] const StaticSlot* find(std::uint32_t instance, std::uint32_t slot, std::uint32_t version) const {
        const auto found = blocks_.find(key(instance, slot));
        return found != blocks_.end() && found->second.version == version ? &found->second.slot : nullptr;
    }

    // Its block made again with `rows` (`vertex_rows` then `pixel_rows`); the one it replaces is given up.
    const StaticSlot& write(std::uint32_t instance, std::uint32_t slot, std::uint32_t version, const float* rows,
                            std::uint32_t vertex_rows, std::uint32_t pixel_rows) {
        Block& block = blocks_[key(instance, slot)];
        const std::size_t vertex_bytes = aligned(std::size_t{vertex_rows} * 16u);
        const std::size_t size = vertex_bytes + aligned(std::size_t{pixel_rows} * 16u);
        if (block.place.cpu != nullptr) {
            held_.push_back(block.place);
        }
        block.place = take(size);
        block.version = version;
        std::memcpy(block.place.cpu, rows, std::size_t{vertex_rows} * 16u);
        std::memcpy(block.place.cpu + vertex_bytes, rows + std::size_t{vertex_rows} * 4u, std::size_t{pixel_rows} * 16u);
        block.slot.vertex_rows = block.place.gpu;
        block.slot.pixel_rows = block.place.gpu + vertex_bytes;
        block.slot.cpu = nullptr;
        ++writes_;
        return block.slot;
    }

    // An instance the renderer forgot: its blocks are given up.
    void forget(std::uint32_t instance) {
        for (auto it = blocks_.begin(); it != blocks_.end();) {
            if (static_cast<std::uint32_t>(it->first >> 32u) == instance) {
                held_.push_back(it->second.place);
                it = blocks_.erase(it);
            } else {
                ++it;
            }
        }
    }

    // A walk starts: the frames that may read what was given up before it are submitted, under `submitted_fence`.
    void walk_began(std::uint64_t submitted_fence) {
        for (const Place& place : held_) {
            fenced_.push_back(Fenced{place, submitted_fence});
        }
        held_.clear();
    }
    // What frames up to `completed_fence` read may be written again.
    void reclaim(std::uint64_t completed_fence) {
        for (std::size_t i = 0; i < fenced_.size();) {
            if (fenced_[i].fence <= completed_fence) {
                free_[fenced_[i].place.size].push_back(fenced_[i].place);
                fenced_[i] = fenced_.back();
                fenced_.pop_back();
            } else {
                ++i;
            }
        }
    }

    // Blocks written since the start (--diagnostics gpu-passes: [draw-counts]).
    [[nodiscard]] std::uint64_t writes() const noexcept { return writes_; }
    [[nodiscard]] std::size_t count() const noexcept { return blocks_.size(); }

private:
    static constexpr std::size_t kAlign = 256u;  // a constant buffer's place on every API
    static constexpr std::size_t kPage = 64u * 1024u;
    struct Place {
        std::byte* cpu = nullptr;
        gpu::Address gpu = 0u;
        std::size_t size = 0u;
    };
    struct Block {
        Place place;
        StaticSlot slot;
        std::uint32_t version = 0u;
    };
    struct Fenced {
        Place place;
        std::uint64_t fence = 0u;
    };
    [[nodiscard]] static std::uint64_t key(std::uint32_t instance, std::uint32_t slot) noexcept {
        return std::uint64_t{instance} << 32u | slot;
    }
    [[nodiscard]] static std::size_t aligned(std::size_t bytes) noexcept {
        return (std::max<std::size_t>(bytes, 16u) + kAlign - 1u) & ~(kAlign - 1u);
    }
    Place take(std::size_t size) {
        auto& sized = free_[size];
        if (!sized.empty()) {
            const Place place = sized.back();
            sized.pop_back();
            return place;
        }
        if (!page_ || page_used_ + size > page_capacity_) {
            page_capacity_ = std::max(size, kPage);
            page_ = gpu::create_upload_memory(device_, page_capacity_, "Nebula Material Instances", gpu::UploadPlace::Host,
                                              gpu::UploadUse::Constants);
            if (!page_) {
                throw std::runtime_error("no memory for material instance blocks");
            }
            pages_.push_back(page_);
            page_used_ = 0u;
        }
        const Place place{page_.cpu + page_used_, page_.gpu + page_used_, size};
        page_used_ += size;
        return place;
    }

    gpu::Device* device_ = nullptr;
    std::unordered_map<std::uint64_t, Block> blocks_;
    std::unordered_map<std::size_t, std::vector<Place>> free_;
    std::vector<Place> held_;
    std::vector<Fenced> fenced_;
    std::vector<gpu::UploadMemory> pages_;
    gpu::UploadMemory page_;
    std::size_t page_used_ = 0u, page_capacity_ = 0u;
    std::uint64_t writes_ = 0u;
};

}  // namespace galaxy::render::core
