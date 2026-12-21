// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The cook's micromaps uploaded and given to the meshes' structures (galaxy/render/rt/rt_omm_upload.h).
#include "galaxy/render/rt/rt_omm_upload.h"

#include "render/rt/rt_geometry.h"

#include <algorithm>

namespace galaxy::render::rt {

void MicromapUploads::queue(std::uint64_t key, const CookedMicromapChoice& choice) {
    if (choice.plan != CookedMicromapPlan::Give || choice.bytes.empty()) {
        forget(key);
        decided_.insert(key);
        ++stats_.declined;
        return;
    }
    decided_.insert(key);
    Waiting& waiting = queue_[key];
    waiting.bytes.assign(choice.bytes.begin(), choice.bytes.end());
    waiting.input = choice.input;
    waiting.input.buffer = kNoBuffer;
    waiting.tag = choice.tag;
    waiting.order = next_order_++;
    stats_.waiting = static_cast<std::uint32_t>(queue_.size());
}

void MicromapUploads::forget(std::uint64_t key) noexcept {
    queue_.erase(key);
    decided_.erase(key);
    given_.erase(key);
    stats_.waiting = static_cast<std::uint32_t>(queue_.size());
}

std::uint32_t MicromapUploads::drop_all() {
    std::uint32_t dropped = 0u;
    for (const std::uint64_t key : given_) {
        dropped += geometry_.drop_micromap(key) ? 1u : 0u;
    }
    stats_.dropped += dropped;
    queue_.clear();
    decided_.clear();
    given_.clear();
    stats_.waiting = 0u;
    return dropped;
}

void MicromapUploads::clear() noexcept {
    queue_.clear();
    decided_.clear();
    given_.clear();
    retired_.clear();  // the back end's stop frees its buffers
    stats_.waiting = 0u;
}

void MicromapUploads::frame(std::uint64_t most_bytes) {
    stats_.given_frame = 0u;
    ++frame_;
    std::erase_if(retired_, [&](const std::pair<std::uint64_t, std::uint32_t>& entry) {
        if (frame_ <= entry.first + kFramesToRelease) {
            return false;
        }
        backend_.free_buffer(entry.second);
        return true;
    });
    if (queue_.empty()) {
        return;
    }
    // The oldest first, so a stage's meshes arrive in the order they were wanted.
    std::vector<std::pair<std::uint64_t, std::uint64_t>> order;
    order.reserve(queue_.size());
    for (const auto& [key, waiting] : queue_) {
        order.emplace_back(waiting.order, key);
    }
    std::sort(order.begin(), order.end());
    std::uint64_t uploaded = 0u;
    for (const auto& [unused, key] : order) {
        (void)unused;
        auto found = queue_.find(key);
        Waiting& waiting = found->second;
        if (geometry_.micromap_tag(key) != 0u) {
            // The structure holds a micromap already (this one, given before a device restart kept it, or another's).
            queue_.erase(found);
            continue;
        }
        if (geometry_.name(key) == 0u || !geometry_.takes_micromap(key)) {
            continue;  // not built yet, or waiting for a build or a micromap already given
        }
        if (geometry_.triangles(key) != waiting.input.triangles) {
            // Its structure was built from another form (wanted since): this micromap is not its.
            ++stats_.refused;
            queue_.erase(found);
            continue;
        }
        if (uploaded != 0u && uploaded + waiting.bytes.size() > most_bytes) {
            break;  // the rest in the next frames
        }
        const std::uint32_t buffer = backend_.make_filled_buffer(waiting.bytes, "Nebula RT Cooked Micromap");
        if (buffer == kNoBuffer) {
            ++stats_.no_memory;
            break;  // the device is full: try again next frame
        }
        MicromapInput input = waiting.input;
        input.buffer = buffer;
        if (geometry_.give_micromap(key, input, waiting.tag)) {
            given_.insert(key);
            ++stats_.given;
            ++stats_.given_frame;
        } else {
            // Taken by nothing: the copy recorded into it this frame still runs, so it goes once no frame can read it.
            retired_.emplace_back(frame_, buffer);
            ++stats_.refused;
        }
        uploaded += waiting.bytes.size();
        stats_.uploaded_bytes += waiting.bytes.size();
        queue_.erase(found);
    }
    stats_.waiting = static_cast<std::uint32_t>(queue_.size());
}

}  // namespace galaxy::render::rt
